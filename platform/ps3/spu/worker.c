#include "abi.h"
#include <stddef.h>
#include <spu_intrinsics.h>
#include <spu_mfcio.h>
#include <sys/spu_thread.h>
#include "kernel.h"
#include "opacity.h"
#include "roof.h"

_Static_assert(sizeof(BaronySpuJob) == 16 + BARONY_SPU_PARAMS, "SPU command ABI");

enum { DMA_TAG = 1 };
static BaronySpuJob job __attribute__((aligned(128)));
static unsigned char src[BARONY_SPU_CHUNK] __attribute__((aligned(128)));
static unsigned char dst[BARONY_SPU_CHUNK] __attribute__((aligned(128)));
static uint32_t reply __attribute__((aligned(16)));

static inline void drain(void)
{
    spu_mfcstat(MFC_TAG_UPDATE_ALL);
    // LS data is changed by the MFC outside the compiler's view.
    __asm__ volatile("" ::: "memory");
}

static inline void acknowledge(uint64_t ea, uint32_t ticket)
{
    reply = ticket;
    __asm__ volatile("" ::: "memory");
    // Fence against the final output DMA on this tag before publishing.
    mfc_putf(&reply, ea, sizeof(reply), DMA_TAG, 0, 0);
    drain();
}

// Publish opacity independently. The PPU can start filtering the lightmap
// while the SPU is still walking rays. No byte in this output range changes
// until the PPU retires the whole job.
static inline void prepare_tiles(uint64_t input, uint64_t output, uint64_t mailbox, uint32_t ticket)
{
    static int32_t raw[3*1024] __attribute__((aligned(128)));
    const ViewParams* p = (const ViewParams*)job.params;
    ViewInput* view = (ViewInput*)src;
    const unsigned cells = (p->rawTiles + 15u) & ~15u;
    for (unsigned base = 0; base < cells; base += 1024) {
        const unsigned n = cells-base < 1024 ? cells-base : 1024;
        mfc_get(raw, input + VIEW_RAW + base*12, n*12, DMA_TAG, 0, 0);
        drain();
        barony_opacity(raw, view->blocked+base, n, p->transparent);
    }
    // Use the visibility output as scratch until the fenced put completes.
    barony_neighbors(view->blocked, dst, p->rawTiles, p->h);
    __asm__ volatile("" ::: "memory");
    mfc_put(dst, output + VIEW_RAW, cells, DMA_TAG, 0, 0);
    acknowledge(mailbox + 16, ticket);
}

int main(uint64_t mailbox, uint64_t srcEA, uint64_t dstEA)
{
    const uint64_t jobEA = mailbox + offsetof(BaronySpuMailbox, command);
    const uint64_t replyEA = mailbox + offsetof(BaronySpuMailbox, reply);
    mfc_write_tag_mask(1u << DMA_TAG);
    acknowledge(replyEA, BARONY_SPU_BOOT);
    for (;;) {
        const uint32_t ticket = spu_read_signal1(); // sleep between submissions
        if (ticket == BARONY_SPU_STOP) {
            acknowledge(replyEA, ticket);
            spu_thread_exit(0);
            return 0;
        }
        mfc_get(&job, jobEA, sizeof(job), DMA_TAG, 0, 0);
        drain();
        unsigned first = 0;
        while (first < job.count) {
            const unsigned left = job.count - first;
            const unsigned count = left < job.chunkCount ? left : job.chunkCount;
            mfc_get(src, srcEA + first * job.inputStride, count * job.inputStride, DMA_TAG, 0, 0);
            // This also drains the previous chunk's write before reusing dst.
            drain();
            const ViewParams* p = (const ViewParams*)job.params;
            if (p->w == BARONY_ROOF) {
                roof_solve((const RoofJob*)job.params,(const RoofCells*)src,(RoofCells*)dst);
            } else {
                if (p->rawTiles > 0 && p->rawTiles <= VIEW_TILE_LIMIT &&
                    job.inputStride == offsetof(ViewInput, blocked))
                    prepare_tiles(srcEA, dstEA, mailbox, ticket);
                barony_kernel(src, dst, count, first, job.params);
            }
            __asm__ volatile("" ::: "memory");
            mfc_put(dst, dstEA + first * job.outputStride, count * job.outputStride, DMA_TAG, 0, 0);
            first += count;
        }
        acknowledge(replyEA, ticket);
    }
}

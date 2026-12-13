"""Compile the native savedata wait paths on Linux with simulated syscalls."""
from pathlib import Path
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
PLATFORM = HERE.parents[2] / "platform/ps3"


def body(source, signature):
    """Keep exact native function text and fail if the source changes shape."""
    assert source.count(signature) == 1, signature
    start = source.index(signature)
    indent = signature[:len(signature) - len(signature.lstrip())]
    end = source.index("\n" + indent + "}\n", start)
    return source[start:end + len(indent) + 3]


def main():
    savedata = (PLATFORM / "storage/savedata.cpp").read_text()
    game = (PLATFORM / "game.cpp").read_text()
    with tempfile.TemporaryDirectory(prefix="barony-wait-") as tmp:
        out = Path(tmp)
        # Keep the ABI adapters and their thread checks. Only the syscall,
        # underlying service, and GPU implementations are simulated.
        begin = savedata.index("namespace {\nvoid (*pump)")
        end = savedata.index("namespace detail {", begin)
        (out / "pump.inc").write_text(savedata[begin:end])
        (out / "worker.inc").write_text(
            body(savedata, "    static void worker(void* arg) {") +
            body(savedata, "    Result run() {"))
        (out / "draw.inc").write_text(body(game, "static void profileWait(bool writing) {"))
        exe = out / "wait"
        subprocess.run(["g++", "-std=c++17", "-pthread", "-DBARONY_PS3", "-Wall", "-Wextra", "-Werror",
                        "-I", str(out), "-I", str(PLATFORM / "storage"),
                        "-fsanitize=address,undefined", "-g", "-O1",
                        str(HERE / "storage_wait.cpp"), "-o", str(exe)], check=True)
        subprocess.run([str(exe)], check=True, timeout=30)


if __name__ == "__main__":
    main()

#include "LoadingScreen.hpp"
#include "Frame.hpp"
#include "Image.hpp"
#include "Field.hpp"
#include "Button.hpp"
#ifdef BARONY_PS3
#include "Text.hpp"
#include "platform/ps3/game.hpp"
#include "platform/ps3/content/index.h"
#include "platform/ps3/render.hpp"
#include "platform/ps3/ui/backdrop.hpp"
#ifdef BARONY_PS3_DEBUG_PROFILE
#include "platform/ps3/debug_marker.hpp"
#endif
#endif

#include "../main.hpp"
#include "../game.hpp"
#include "../draw.hpp"
#include "../prng.hpp"
#include "../mod_tools.hpp"

#include "../engine/tasks.hpp"
#include <thread>
#include <cassert>
#include <iterator>

static barony_tasks::Mutex loading_mutex;
static framebuffer loading_fb;
constexpr Uint32 loading_bar_color_empty  = makeColor(255, 76, 49, 127);
constexpr Uint32 loading_bar_color_filled = makeColor(255, 76, 49, 255);
Uint32 loadingticks = 0;

static void baseCreateLoadingScreen(real_t progress, const char* background_image) {
	barony_tasks::Guard lock(loading_mutex);

	if (!background_image) {
	    // clears any existing player UI...
	    Frame::guiDestroy();
	    Frame::guiInit();
	}

	const SDL_Rect fullscreen{0, 0,
	    Frame::virtualScreenX, Frame::virtualScreenY};

	auto loading_frame = gui->addFrame("loading_frame");
	loading_frame->setSize(fullscreen);
	loading_frame->setActualSize(fullscreen);
	loading_frame->setBorder(0);
	loading_frame->setColor(0);

	// background image
	if (background_image) {
	    loading_frame->addImage(
		    fullscreen,
		    makeColor(255, 255, 255, 255),
		    background_image,
		    "backdrop"
	    );

		// loading bar
		auto loading_bar = loading_frame->addFrame("loading_bar");
		loading_bar->setSize(SDL_Rect{(Frame::virtualScreenX - 1168) / 2, Frame::virtualScreenY - (720 - 474), 1168, 228});
		{
			// background
			auto background = loading_bar->addImage(
				SDL_Rect{0, 0, 1132, 190},
				0xffffffff,
				"images/ui/LoadingScreen/LoadingBar/UI_Loading_Bar_BodyUnder_00.png",
				"background"
			);

			// gas
			auto gas = loading_bar->addImage(
				SDL_Rect{52, 114, 0, 36},
				0xffffffff,
				"images/ui/LoadingScreen/LoadingBar/Gas/000.png",
				"gas"
			);
			gas->tiled = true;

			// bubbles
			auto bubbles = loading_bar->addImage(
				SDL_Rect{52, 102, 0, 60},
				0xffffffff,
				"images/ui/LoadingScreen/LoadingBar/Bubbles/000.png",
				"bubbles"
			);
			bubbles->tiled = true;

			// foreground
			auto foreground = loading_bar->addImage(
				SDL_Rect{28, 90, 1140, 138},
				0xffffffff,
				"images/ui/LoadingScreen/LoadingBar/UI_Loading_Bar_FlourishOver_00.png",
				"foreground"
			);

			// gungnir tip
			auto gungnir = loading_bar->addImage(
				SDL_Rect{-16, 98, 112, 66},
				0xffffffff,
				"images/ui/LoadingScreen/LoadingBar/UI_Loading_GungnirMiddle_00.png",
				"gungnir"
			);
		}
	} else {
        // dimmer
        loading_frame->addImage(
	        fullscreen,
	        makeColor(0, 0, 0, 63),
	        "images/system/white.png",
	        "dimmer"
        );

#ifndef EDITOR
	    // create framebuffer for background
	    loading_fb.init(xres, yres, GL_LINEAR, GL_LINEAR);
	    loading_fb.bindForWriting();
        GL_CHECK_ERR(glClearColor(0.f, 0.f, 0.f, 0.f));
        GL_CHECK_ERR(glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT));
	    drawAllPlayerCameras();
        loading_fb.unbindForWriting();
#endif

		// spinning widget
		loading_frame->addImage(
			SDL_Rect{10, 10, 100, 100},
			makeColor(255, 255, 255, 255),
			"images/ui/LoadingScreen/boulder0.png",
			"spinning_widget"
		);
	}

	// Loading... text
	//auto label = loading_frame->addField("loading_label", 128);
    //label->setSize(fullscreen);
    //label->setJustify(Field::justify_t::CENTER);
	//label->setFont("fonts/pixel_maz.ttf#64#2");
	//label->setText(Language::get(709));
}

#ifdef BARONY_PS3
namespace {
GLuint backgroundTexture = 0;
void releaseBackground() {
	if (backgroundTexture) {
		glDeleteTextures(1, &backgroundTexture);
		backgroundTexture = 0;
	}
}

void loadBackground(const char* name) {
	using B = barony::ui::Backdrop;
	releaseBackground();
	const char* relative = name[0] == '#' ? name + 1 : name;
	char path[1024];
	const int len = std::snprintf(path, sizeof path, "%s%s", BASE_DATA_DIR, relative);
	if (len < 0 || size_t(len) >= sizeof path ||
		barony_lookup(path, path, sizeof path, nullptr) != BARONY_FILE) {
		printlog("[Loading] Missing backdrop %s", relative);
		return;
	}
	auto* file = std::fopen(path, "rb");
	if (!file) {
		printlog("[Loading] Could not open %s", relative);
		return;
	}
	// This texture has no CPU readers. Populate it before the first draw,
	// then use the normal image shader, blending and deferred release.
	const auto handle = barony::gpu::upload(B::width, B::height, nullptr, 0);
	const bool loaded = handle && B::decode(file, [handle](int y, const unsigned char* pixels) {
		return barony::gpu::update(handle, {0, y, B::width, B::rows}, pixels, B::stride);
	});
	std::fclose(file);
	if (!loaded) {
		if (handle) barony::gpu::release(handle);
		printlog("[Loading] Could not stream %s", relative);
		return; // The loading bar and caption are independent of the picture.
	}
	glGenTextures(1, &backgroundTexture);
	glBindTexture(GL_TEXTURE_2D, backgroundTexture);
	auto* texture = barony::render::findTexture(backgroundTexture);
	texture->w = B::width;
	texture->h = B::height;
	texture->device = handle;
	texture->linear = true;
	texture->repeat = false;
	printlog("[Loading] Ready %s", relative);
}

void drawBackground(const SDL_Rect& viewport, Uint32 tint) {
	using B = barony::ui::Backdrop;
	if (backgroundTexture)
		Image::draw(backgroundTexture, B::width, B::height, nullptr, viewport, viewport, tint);
}

unsigned selectBackground(unsigned next) {
#ifdef BARONY_PS3_DEBUG_PROFILE
	static const bool replay = [] {
		auto* file = std::fopen("/app_home/transition-probe.txt", "rb");
		const bool enabled = barony::debug::requested(file);
		if (file) std::fclose(file);
		return enabled;
	}();
	if (replay && currentlevel == 6) return 3;
#endif
	return next;
}
}
#endif

static constexpr const char* backdrops[] = {
	"#images/ui/LoadingScreen/backdrop0.png",
	"#images/ui/LoadingScreen/backdrop1.png",
	"#images/ui/LoadingScreen/backdrop2.png",
	"#images/ui/LoadingScreen/backdrop4.png"
};

void createLoadingScreen(real_t progress) {
	baseCreateLoadingScreen(progress, backdrops[local_rng.uniform(0, int(std::size(backdrops)) - 1)]);
}

#ifdef BARONY_PS3
namespace {
// Only the percentage crosses threads. The map worker never waits for a
// texture upload or a display flip, nor does it touch any live GUI widgets.
std::atomic<int> levelProgress{-1};
unsigned backdrop = 0;
bool transitionActive = false;

void drawTransition(int percent, Uint8 alpha) {
	// Use the stock loading art in its original 720p coordinate system. The
	// native Image shader repeats the two fill textures across the bar.
	const SDL_Rect viewport{0, 0, 1280, 720};
	const Uint32 tint = makeColor(255, 255, 255, alpha);
	auto draw = [&](const char* name, SDL_Rect rect, const SDL_Rect* src = nullptr) {
		if (auto image = Image::get(name)) image->drawColor(src, rect, viewport, tint);
	};
	drawBackground(viewport, tint);
	// Leave the lower-right corner clear for the profile activity toast.
	constexpr int x = 56, y = 400;
	draw("images/ui/LoadingScreen/LoadingBar/UI_Loading_Bar_BodyUnder_00.png", {x, y, 1132, 190});
	const int fill = std::clamp(percent, 0, 100) * 1062 / 100;
	// Keep the last pair of liquid textures during the fade into gameplay.
	// No additional reads of animation frames during the first HUD frames.
	static unsigned frame = 0;
	if (percent < 100) frame = SDL_GetTicks() / 80;
	auto liquid = [&](const char* layer, unsigned frames, int top, int height) {
		char path[80];
		std::snprintf(path, sizeof(path), "images/ui/LoadingScreen/LoadingBar/%s/%03u.png",
			layer, frame % frames);
		const SDL_Rect src{0, 0, fill, height};
		draw(path, {x + 52, y + top, fill, height}, &src);
	};
	liquid("Gas", 6, 114, 36);
	liquid("Bubbles", 12, 102, 60);
	draw("images/ui/LoadingScreen/LoadingBar/UI_Loading_Bar_FlourishOver_00.png", {x + 28, y + 90, 1140, 138});
	draw("images/ui/LoadingScreen/LoadingBar/UI_Loading_GungnirMiddle_00.png", {x + fill - 16, y + 98, 112, 66});
	if (auto label = Text::get(Language::get(709), "fonts/pixel_maz.ttf#32#2",
			makeColorRGB(255, 228, 158), makeColorRGB(0, 0, 0))) {
		const int w = label->getWidth(), h = label->getHeight();
		label->drawColor({}, {(viewport.w - w) / 2, y + 46 - h / 2, w, h}, viewport, tint);
	}
}
}

void presentLevelTransition(int percent) {
	barony::platform::setDeathCamera(false);
	if (!initialized || !mainloop) return;
	// Do not change the game's random stream to choose a loading screen.
	if (!transitionActive) {
		if (!percent) backdrop = selectBackground((backdrop + 1) % std::size(backdrops));
		loadBackground(backdrops[backdrop]);
	}
	transitionActive = true;
	const bool wasLoading = loading;
	if (!wasLoading) loading = true;
	drawClearBuffers();
	drawTransition(std::max(5, percent), 255);
	GO_SwapBuffers(screen);
	if (!wasLoading) loading = false;
}

bool drawLevelTransitionFade() {
	// The first HUD frame can be expensive. Fade from the artwork instead
	// of presenting the fully black frame left behind by the menu fade.
	if (fadeout || fadealpha <= 0) {
		releaseBackground();
		transitionActive = false;
	}
	if (!transitionActive) return false;
	drawTransition(100, fadealpha);
	return true;
}
#endif

void createLevelLoadScreen(real_t progress) {
#ifdef BARONY_PS3
	// Retain the desktop level UI reset, but skip the faded camera capture
	// and the 30 full-size boulder textures. Flip before starting the worker
	// so the art also covers the synchronous fallback in barony_tasks.
	Frame::guiDestroy();
	Frame::guiInit();
	levelProgress = int(progress);
	presentLevelTransition(0);
#else
    baseCreateLoadingScreen(progress, nullptr); // create loading screen with no background
#endif
}

void doLoadingScreen() {
#ifdef BARONY_PS3
	const int progress = levelProgress.load();
	if (progress >= 0) {
		const auto before = loadingticks;
		(void)handleEvents();
		if (before != loadingticks) presentLevelTransition(progress);
		return;
	}
#endif
	barony_tasks::Guard lock(loading_mutex);
	auto loading_frame = gui->findFrame("loading_frame"); assert(loading_frame);
	if (!loading_frame)
	{
		return;
	}

	const Uint32 oldTicks = loadingticks;
	(void)handleEvents();
	if (oldTicks != loadingticks) {
		// spinning widget
		auto spinning_widget = loading_frame->findImage("spinning_widget");
		if (spinning_widget) {
			// build new image path
			const char path[] = "images/ui/LoadingScreen/boulder";
			auto image_num = spinning_widget->path.substr(sizeof(path) - 1);
			int i = (int)strtol(image_num.c_str(), nullptr, 10);
			i = (i + 1) % 30;

			// assign image path
			spinning_widget->path = std::string(path) + std::to_string(i) + ".png";
		}

		// loading bar
		auto loading_bar = loading_frame->findFrame("loading_bar");
		if (loading_bar) {
			// gas
			if (loadingticks % 4 == 0) {
				auto gas = loading_bar->findImage("gas");
				if (gas) {
					constexpr int num_frames = 6;

					// build new image path
					const char path[] = "images/ui/LoadingScreen/LoadingBar/Gas/";
					auto image_num = gas->path.substr(sizeof(path) - 1);
					int i = (int)strtol(image_num.c_str(), nullptr, 10);
					i = (i + 1) % num_frames;

					// assign image path
					char buf[256];
					snprintf(buf, sizeof(buf), "%s%0.3d.png", path, i);
					gas->path = buf;
				}
			}

			// bubbles
			if (loadingticks % 4 == 2) {
				auto bubbles = loading_bar->findImage("bubbles");
				if (bubbles) {
					constexpr int num_frames = 12;

					// build new image path
					const char path[] = "images/ui/LoadingScreen/LoadingBar/Bubbles/";
					auto image_num = bubbles->path.substr(sizeof(path) - 1);
					int i = (int)strtol(image_num.c_str(), nullptr, 10);
					i = (i + 1) % num_frames;

					// assign image path
					char buf[256];
					snprintf(buf, sizeof(buf), "%s%0.3d.png", path, i);
					bubbles->path = buf;
				}
			}
		}

		// render
		drawClearBuffers();
		if (loading_fb.fbo) {
		    loading_fb.bindForReading();
            loading_fb.draw();
		}
		if (fadealpha > 0) {
			drawRect(NULL, makeColor(0, 0, 0, 255), fadealpha);
		}
		gui->process();
		gui->predraw();
		gui->draw();
		gui->postdraw();
		GO_SwapBuffers(screen);
	}
}

void updateLoadingScreen(real_t progress) {
#ifdef BARONY_PS3
	const int previous = levelProgress.load();
	if (previous >= 0) {
		// Reserve the end of the bar for chunk creation and the autosave.
		levelProgress = std::max(previous, int(progress * 0.8));
		return;
	}
#endif
	barony_tasks::Guard lock(loading_mutex);
	auto loading_frame = gui->findFrame("loading_frame");
	if (!loading_frame)
	{
		return;
	}

#if 0
	// update red progress bar (deprecated)
	auto progress_filled = loading_frame->findImage("progress_filled");
	if (progress_filled)
	{
		progress_filled->pos = SDL_Rect{0,
		    Frame::virtualScreenY - 64,
		    (int)((Frame::virtualScreenX * progress) / (real_t)100),
		    64};
	}

	// update percentage text (deprecated)
	auto text = loading_frame->findField("text");
	if (text) {
		char buf[8];
		snprintf(buf, sizeof(buf), "%d%%", (int)progress);
		text->setText(buf);
	}
#endif

	// update loading bar
	auto loading_bar = loading_frame->findFrame("loading_bar");
	if (loading_bar) {
		const int size = ((int)progress * 1062) / 100;

		// gas
		auto gas = loading_bar->findImage("gas");
		if (gas) {
			gas->pos.w = size;
		}

		// bubbles
		auto bubbles = loading_bar->findImage("bubbles");
		if (bubbles) {
			bubbles->pos.w = size;
		}

		// gungnir
		auto gungnir = loading_bar->findImage("gungnir");
		if (gungnir) {
			gungnir->pos.x = size - 16;
		}
	}
}

void destroyLoadingScreen() {
#ifdef BARONY_PS3
	if (levelProgress.exchange(-1) >= 0) {
		presentLevelTransition(80);
		return;
	}
#endif
	barony_tasks::Guard lock(loading_mutex);
	gui->remove("loading_frame");
	loading_fb.destroy();
}

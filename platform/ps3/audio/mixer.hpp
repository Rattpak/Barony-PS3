#pragma once
namespace barony::audio {
enum Bus : unsigned { Music, Gameplay, Ambient, Environment, Notification, Buses };
bool start(const char* root);
void stop();
void update(bool paused);
void volume(float master, float music, float gameplay, float ambient, float environment, float notification);
void effect(unsigned id, unsigned level, Bus bus, float left=1.f, float right=1.f, bool spatial=false);
}

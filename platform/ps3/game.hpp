#pragma once
namespace barony::platform {
void log(const char* line);
void milestone(const char* stage,bool ok=true,const char* detail="");
void memory(const char* stage);
bool pump();
bool present();
void setDeathCamera(bool active);
bool menuReady();
#ifdef BARONY_PS3_DEBUG_PROFILE
const char* testName();
unsigned testSeed();
bool scripted();
void captureNext(const char* stage);
#endif
}

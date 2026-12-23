#pragma once
// What the port needs from Android that SDL has no call for. The other half is
// android/app/src/main/java/com/offroadrecomp/android/OffroadActivity.java.
#include <atomic>
#include <cstdint>
#include <string>

#include "net/http.h"

namespace offroad::android {

#ifdef __ANDROID__
// Opens the system's file picker. The files chosen are copied into {files}/roms, as Android
// gives an app no path to them, and each arrives as SDL_EVENT_DROP_FILE.
void pick_games();

// One request through Java's HttpURLConnection: Android has no libcurl for apps to use.
// `post` null: a GET.
net::HttpReply http_request(const std::string& url, const char* post, const char* content_type, const std::string& agent,
                            std::uint64_t from, const net::HttpSink& sink, const std::atomic<bool>& stop);

// Gives the achievements library the same way to the internet.
void provide_achievements_http();
#endif

} // namespace offroad::android

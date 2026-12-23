#include "platform/android.h"

#ifdef __ANDROID__

#include <SDL3/SDL.h>
#include <jni.h>

#include <thread>
#include <vector>

#include <rl_retroachievements.h>

namespace offroad::android {

namespace {
// Java's side of a request, as nativeHttp... below are told it.
struct Transfer {
    const net::HttpSink* sink;
    const std::atomic<bool>* stop;
    int status = 0;
    bool refused = false;  // the sink had enough
};

// What httpRequest in OffroadActivity.java returns.
enum : int { kDone = 0, kNoConnection = 1, kTimedOut = 2, kNotSecure = 3, kLost = 4, kStopped = 5 };

// Clears what Java threw, if anything; true when it did.
bool threw(JNIEnv* env) {
    if (!env->ExceptionCheck()) return false;
    env->ExceptionDescribe();  // to logcat
    env->ExceptionClear();
    return true;
}

// Local references go back when this does: these threads never return to Java by themselves.
struct Frame {
    JNIEnv* env;
    bool ok;
    explicit Frame(JNIEnv* e) : env(e), ok(e && e->PushLocalFrame(16) == 0) {}
    ~Frame() { if (ok) env->PopLocalFrame(nullptr); }
    Frame(const Frame&) = delete;
    Frame& operator=(const Frame&) = delete;
};
} // namespace

void pick_games() {
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    Frame frame(env);
    if (!frame.ok) return;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return;
    const jmethodID m = env->GetMethodID(env->GetObjectClass(activity), "pickGames", "()V");
    if (threw(env) || !m) return;
    env->CallVoidMethod(activity, m);
    threw(env);
}

net::HttpReply http_request(const std::string& url, const char* post, const char* content_type, const std::string& agent,
                            std::uint64_t from, const net::HttpSink& sink, const std::atomic<bool>& stop) {
    net::HttpReply r;
    r.error = "no connection to the server";
    auto* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    Frame frame(env);
    if (!frame.ok) return r;
    // Through the activity's own class: FindClass from a native thread only sees the system's.
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!activity) return r;
    const jclass cls = env->GetObjectClass(activity);
    const jmethodID m = env->GetStaticMethodID(
        cls, "httpRequest", "(JLjava/lang/String;[BLjava/lang/String;Ljava/lang/String;J)I");
    if (threw(env) || !m) return r;

    jbyteArray body = nullptr;
    if (post) {
        const auto n = jsize(SDL_strlen(post));
        body = env->NewByteArray(n);
        if (threw(env) || !body) return r;
        env->SetByteArrayRegion(body, 0, n, reinterpret_cast<const jbyte*>(post));
    }
    const jstring jurl = env->NewStringUTF(url.c_str());
    const jstring jtype = content_type ? env->NewStringUTF(content_type) : nullptr;
    const jstring jagent = env->NewStringUTF(agent.c_str());
    if (threw(env)) return r;

    Transfer t{&sink, &stop};
    const jint rc = env->CallStaticIntMethod(cls, m, jlong(reinterpret_cast<std::intptr_t>(&t)), jurl, body, jtype, jagent, jlong(from));
    const bool failed = threw(env);
    r.status = t.status;
    if (stop || t.refused || rc == kStopped) r.error = "stopped";
    else if (failed || rc == kLost) r.error = "the connection was lost";
    else if (rc == kDone) r.error.clear();
    else if (rc == kTimedOut) r.error = "the server stopped answering";
    else if (rc == kNotSecure) r.error = "the secure connection failed";
    return r;
}

void provide_achievements_http() {
    rl_ra_set_http(
        [](const char* url, const char* post, const char* type, const char* agent, rl_ra_http_done_fn done, void* token, void*) {
            std::thread([url = std::string(url), has_post = post != nullptr, post = std::string(post ? post : ""),
                         type = std::string(type ? type : "application/x-www-form-urlencoded"), agent = std::string(agent ? agent : ""),
                         done, token] {
                std::vector<char> body;
                const std::atomic<bool> never{false};
                net::HttpSink sink;
                sink.data = [&](const void* p, std::size_t n) {
                    if (body.size() + n > (32u << 20)) return false;
                    const char* c = static_cast<const char*>(p);
                    body.insert(body.end(), c, c + n);
                    return true;
                };
                const net::HttpReply r = http_request(url, has_post ? post.c_str() : nullptr, type.c_str(), agent, 0, sink, never);
                const std::size_t n = body.size();
                body.push_back(0);  // the library reads it as text
                if (r.complete()) done(token, r.status, body.data(), n);
                else done(token, -1, nullptr, 0);
            }).detach();
        },
        nullptr);
}

} // namespace offroad::android

// --- called from Java, on the thread httpRequest was called on -------------------------------

using offroad::android::Transfer;

extern "C" JNIEXPORT jboolean JNICALL
Java_com_offroadrecomp_android_OffroadActivity_nativeHttpBegin(JNIEnv*, jclass, jlong handle, jint status) {
    auto& t = *reinterpret_cast<Transfer*>(std::intptr_t(handle));
    t.status = int(status);
    t.refused = t.sink->begin && !t.sink->begin(t.status);
    return !t.refused;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_offroadrecomp_android_OffroadActivity_nativeHttpData(JNIEnv* env, jclass, jlong handle, jbyteArray data, jint n) {
    auto& t = *reinterpret_cast<Transfer*>(std::intptr_t(handle));
    if (*t.stop) return JNI_FALSE;
    jbyte* p = env->GetByteArrayElements(data, nullptr);
    if (!p) return JNI_FALSE;
    t.refused = t.sink->data && !t.sink->data(p, std::size_t(n));
    env->ReleaseByteArrayElements(data, p, JNI_ABORT);
    return !t.refused;
}

// This one from the watching thread, while the request is under way.
extern "C" JNIEXPORT jboolean JNICALL
Java_com_offroadrecomp_android_OffroadActivity_nativeHttpStopped(JNIEnv*, jclass, jlong handle) {
    return reinterpret_cast<Transfer*>(std::intptr_t(handle))->stop->load();
}

#endif

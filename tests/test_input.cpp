// Controllers and their seats, the menus' directions, bindings, the wheel's forces, and the
// files everything is saved in. Controllers are pretend ones, as SDL would hand over real ones.
#include <SDL3/SDL.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "core/best_times.h"
#include "core/config.h"
#include "core/paths.h"
#include "input/bindings.h"
#include "input/input.h"
#include "input/pad_keys.h"
#include "input/wheel.h"

using namespace offroad;

namespace {
int failures = 0;
#define CHECK(cond)                                                      \
    do {                                                                 \
        if (!(cond)) {                                                   \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);  \
            ++failures;                                                  \
        }                                                                \
    } while (0)

std::string read_all(const std::filesystem::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

void test_files() {
    std::error_code ec;
    const auto dir = std::filesystem::temp_directory_path() / "offroad-files-test";
    std::filesystem::remove_all(dir, ec);
    const auto file = dir / "a" / "b.txt";
    CHECK(write_whole(file, "one"));  // makes its folder
    CHECK(read_all(file) == "one");
    CHECK(write_whole(file, "") && read_all(file).empty());
    CHECK(write_whole(file, "two"));
    // What can't be written says so, and leaves nothing behind: here a folder is in the way.
    std::filesystem::create_directories(dir / "taken" / "inside", ec);
    CHECK(!write_whole(dir / "taken", "x"));
    CHECK(std::filesystem::is_directory(dir / "taken" / "inside") && !std::filesystem::exists(dir / "taken.tmp"));
    CHECK(!write_whole(file / "under-a-file.txt", "x") && read_all(file) == "two");
    CHECK(dir_entries(dir).size() == 2 && dir_entries(dir / "nowhere").empty() && dir_entries(file).empty());

    // Any name goes there and back, and none stops the game.
    const std::string words = "Stra\xc3\x9f" "e \xe8\xbb\x8a.ZIP";
    CHECK(path_to_utf8(path_from_utf8(words)) == words && lower_ext(path_from_utf8(words)) == ".zip");
    CHECK(path_from_utf8("").empty() && path_to_utf8({}).empty());
    (void)path_from_utf8("bad \xff\xfe text");
#ifdef _WIN32
    const std::filesystem::path half(std::wstring(L"half \xd83d.zip"));  // half a letter: Windows allows it
    CHECK(!path_to_utf8(half).empty() && lower_ext(half) == ".zip");
#endif
    std::filesystem::remove_all(dir, ec);
}

void test_own_track_times() {
    const auto file = std::filesystem::temp_directory_path() / "offroad-own-times.txt";
    BestTimes a, b;
    CHECK(a.add(3, 500, "2026-01-02") == 0 && a.add(1000, 700, "2026-01-02") == 0 && a.add(2'000'000'011, 800, "2026-01-03") == 0);
    CHECK(a.save(file));
    b.load(file);
    CHECK(b.list(3).size() == 1 && b.list(1000).size() == 1 && b.list(2'000'000'011).size() == 1);
    CHECK(!b.list(2'000'000'011).empty() && b.list(2'000'000'011)[0].ticks == 800);
    std::error_code ec;
    std::filesystem::remove(file, ec);
}

void test_comma() {
    Settings s;
    bind_key(s, Bind::Nitro, SDL_SCANCODE_COMMA);
    const std::string text = s.keys[std::size_t(Bind::Nitro)];
    CHECK(text.find(',') == std::string::npos);
    CHECK(parse_keys(text) == std::vector<SDL_Scancode>{SDL_SCANCODE_COMMA});
    CHECK(parse_keys(",") == std::vector<SDL_Scancode>{SDL_SCANCODE_COMMA});  // as it was once saved
    CHECK(parse_keys("Up,Z").size() == 2);
}

void test_forces() {
    // The pull and the shake together, at any setting, stay within half the wheel's strength.
    for (int force : {0, 1, 50, 100, 900}) {
        const SDL_HapticEffect spring = wheel_spring(force, 20), shake = wheel_shake(force, 1, 1, 100);
        const double pull = double(spring.condition.right_sat[0]) / 65535, push = double(shake.periodic.magnitude) / 32767;
        CHECK(pull + push <= 0.5 + 1e-3);
        if (force >= 100) CHECK(pull + push > 0.45);
        CHECK(wheel_spring(force, 20, 0).condition.right_sat[0] == 0);
    }
    for (const char* t : {"346e:0006/axis2+half", "346e:0006/axis2-half"}) CHECK(wheel_control_text(parse_wheel_control(t)) == t);
    CHECK(parse_wheel_control("346e:0006/axis2+hal").kind == WheelControl::Kind::None);
    // Two pedals on one axis are two controls; the whole axis is one.
    Settings s;
    bind_wheel(s, WheelBind::Gas, parse_wheel_control("346e:0006/axis2+half"));
    bind_wheel(s, WheelBind::Nitro, parse_wheel_control("346e:0006/axis2-half"));
    CHECK(s.wheel[std::size_t(WheelBind::Gas)] == "346e:0006/axis2+half");
    bind_wheel(s, WheelBind::Coin, parse_wheel_control("346e:0006/axis2+"));
    CHECK(s.wheel[std::size_t(WheelBind::Gas)].empty() && s.wheel[std::size_t(WheelBind::Nitro)].empty());
}

void test_screen_keys() {
    // Every sign a password can hold is on the keyboard, and every key can be reached.
    std::string have;
    for (const TextKeys page : {TextKeys::Small, TextKeys::Capitals, TextKeys::Signs}) {
        const auto& keys = text_keys(page);
        for (const PadKey& k : keys) have += k.kind == PadKey::Letter ? k.text : k.kind == PadKey::Space ? " " : "";
        std::vector<bool> seen(keys.size());
        std::vector<int> todo{10};
        while (!todo.empty()) {
            const int at = todo.back();
            todo.pop_back();
            if (at < 0 || at >= int(keys.size())) { CHECK(false); break; }
            if (seen[std::size_t(at)]) continue;
            seen[std::size_t(at)] = true;
            for (const auto& [dx, dy] : {std::pair{1, 0}, {-1, 0}, {0, 1}, {0, -1}}) todo.push_back(pad_key_next(at, dx, dy, keys));
        }
        CHECK(std::find(seen.begin(), seen.end(), false) == seen.end());
    }
    for (char c = ' '; c < 127; ++c)
        if (have.find(c) == std::string::npos) std::printf("FAIL no key for %c\n", c), ++failures;
}

SDL_JoystickID plug(Uint16 product, const char* name) {
    SDL_VirtualJoystickDesc d;
    SDL_INIT_INTERFACE(&d);
    d.type = SDL_JOYSTICK_TYPE_GAMEPAD;
    d.vendor_id = 0x045e;
    d.product_id = product;
    d.naxes = SDL_GAMEPAD_AXIS_COUNT;
    d.nbuttons = SDL_GAMEPAD_BUTTON_COUNT;
    d.name = name;
    return SDL_AttachVirtualJoystick(&d);
}

void test_seats() {
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        std::printf("  no controllers here: %s\n", SDL_GetError());
        return;
    }
    {
        Settings set;
        Input in;
        in.configure(set);
        auto tell = [&](Uint32 type, SDL_JoystickID id) {
            SDL_Event e{};
            e.type = type;
            e.gdevice.which = id;
            in.handle_event(e, nullptr);
        };
        auto id_at = [&](int seat) { return seat < int(in.pads().size()) && in.pads()[std::size_t(seat)].pad ? in.pads()[std::size_t(seat)].id : 0; };
        const SDL_JoystickID a = plug(0x028e, "First"), b = plug(0x0b12, "Second");
        CHECK(a && b);
        tell(SDL_EVENT_GAMEPAD_ADDED, a);
        tell(SDL_EVENT_GAMEPAD_ADDED, b);
        CHECK(id_at(0) == a && id_at(1) == b && !in.take_lost());

        // Player 1's drops out: player 2 stays player 2.
        tell(SDL_EVENT_GAMEPAD_REMOVED, a);
        SDL_DetachVirtualJoystick(a);
        CHECK(id_at(0) == 0 && id_at(1) == b && in.any_pad());
        const auto lost = in.take_lost();
        CHECK(lost && lost->player == 0 && !in.take_lost());
        SDL_Joystick* jb = SDL_GetJoystickFromID(b);
        CHECK(jb != nullptr);
        auto stick = [&](int x, int y) {
            SDL_SetJoystickVirtualAxis(jb, SDL_GAMEPAD_AXIS_LEFTX, Sint16(x));
            SDL_SetJoystickVirtualAxis(jb, SDL_GAMEPAD_AXIS_LEFTY, Sint16(y));
            SDL_UpdateJoysticks();
        };
        stick(32000, 0);
        in.begin_frames(1);
        MachineInputs m = in.sample_frame();
        CHECK(m.player[1].steer == 1 && m.player[0].steer == 0);
        in.rumble(0, 1, 1, 10);  // the empty seat's
        // Alone on this computer, any controller is player 1's.
        in.set_solo(true);
        m = in.sample_frame();
        CHECK(m.player[0].steer == 1 && m.player[1].steer == 0);
        in.set_solo(false);
        stick(0, 0);

        // Another make doesn't matter: it is back in the empty seat.
        const SDL_JoystickID a2 = plug(0x028e, "First");
        tell(SDL_EVENT_GAMEPAD_ADDED, a2);
        CHECK(id_at(0) == a2 && id_at(1) == b);
        // Both out, and back the other way round: each its own seat.
        tell(SDL_EVENT_GAMEPAD_REMOVED, a2);
        tell(SDL_EVENT_GAMEPAD_REMOVED, b);
        SDL_DetachVirtualJoystick(a2);
        SDL_DetachVirtualJoystick(b);
        CHECK(!in.any_pad());
        const SDL_JoystickID b2 = plug(0x0b12, "Second"), a3 = plug(0x028e, "First");
        tell(SDL_EVENT_GAMEPAD_ADDED, b2);
        tell(SDL_EVENT_GAMEPAD_ADDED, a3);
        CHECK(id_at(0) == a3 && id_at(1) == b2);

        // To any seat and back; and with no game on, the empty ones close up.
        in.swap_seats(1, 1);
        CHECK(id_at(0) == a3 && id_at(1) == 0 && id_at(2) == b2);
        in.swap_seats(3, 1);
        in.swap_seats(0, -1);
        in.swap_seats(2, -1);
        CHECK(id_at(1) == b2 && in.pads().size() == 2);
        tell(SDL_EVENT_GAMEPAD_REMOVED, a3);
        SDL_DetachVirtualJoystick(a3);
        in.close_seats();
        CHECK(id_at(0) == b2 && in.pads().size() == 1);

        // The menus: one step for a push of the stick, more while it is held, none for one
        // held from before the menu opened.
        jb = SDL_GetJoystickFromID(b2);
        std::vector<Action> acts;
        auto step = [&](bool on) { acts.clear(); in.menu_directions(on, false, false, acts); return acts.size(); };
        stick(0, 32000);
        CHECK(step(false) == 0 && step(true) == 0 && step(true) == 0);
        stick(0, 0);
        CHECK(step(true) == 0);
        stick(0, 32000);
        CHECK(step(true) == 1 && acts[0] == Action::Down && step(true) == 0);
        SDL_Delay(430);
        CHECK(step(true) == 1 && acts[0] == Action::Down);
        stick(0, 0);
        step(true);
        stick(32000, 0);
        CHECK(step(true) == 1 && acts[0] == Action::Right);
        SDL_Delay(430);
        CHECK(step(true) == 0);  // left and right don't go on by themselves here
        tell(SDL_EVENT_GAMEPAD_REMOVED, b2);
        SDL_DetachVirtualJoystick(b2);
    }
    SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
}
} // namespace

int input_unit_tests() {
    test_files();
    test_own_track_times();
    test_comma();
    test_forces();
    test_screen_keys();
    test_seats();
    return failures;
}

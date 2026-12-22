#include <SDL3/SDL_main.h>

#include "app/app.h"

#include <exception>

int main(int argc, char* argv[]) {
    try {
        offroad::App app;
        return app.run(argc, argv);
    } catch (const std::exception& e) {  // a last word rather than a window that just goes
        SDL_Log("Stopped by an error: %s", e.what());
        const std::string text = std::string("Offroad Recomp had to stop: ") + e.what() + "\n\nThe log has more: logs/offroad-recomp.log in its data folder.";
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Offroad Recomp", text.c_str(), nullptr);
        return 1;
    }
}

#include <SDL3/SDL_main.h>

#include "app/app.h"

int main(int argc, char* argv[]) {
    offroad::App app;
    return app.run(argc, argv);
}

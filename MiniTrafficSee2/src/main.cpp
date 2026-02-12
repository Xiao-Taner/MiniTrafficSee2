#include "app.h"

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int) {
    App app;
    return app.Run(hInstance);
}

/* Win32 entry point; the full GUI lands in step 5 of the port. */
#include <windows.h>

static int gui_main(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show) {
    (void)instance; (void)prev; (void)cmd; (void)show;
    return 0;
}

#undef WinMain
int WINAPI WinMain(HINSTANCE instance, HINSTANCE prev, LPSTR cmd, int show) {
    return gui_main(instance, prev, cmd, show);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE prev, LPWSTR cmd, int show) {
    (void)cmd;
    return gui_main(instance, prev, NULL, show);
}

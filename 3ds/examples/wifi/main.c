// SPDX-License-Identifier: GPL-3.0-only
// A regular application can use the saved network and show link status.
#include <3dos.h>
#include <d3_net.h>
#include <d3_wifi.h>
#include <string.h>

static bool leaving;
static bool back(void) {
    if (d3_process_events_and_scan_input().pad[0].buttons & D3_BUTTON_B) leaving = true;
    if (d3_debug_active()) {
        char line[D3_DEBUG_LINE_SIZE];
        if (d3_debug_readline(line, sizeof(line)) > 0 && !strcmp(line, "quit")) leaving = true;
    }
    return leaving;
}

static void draw(int state) {
    const d3_color bg = D3_RGB(19, 23, 38), text = D3_RGB(251, 247, 228);
    const d3_color mint = D3_RGB(74, 232, 191), gray = D3_RGB(168, 185, 208);
    const char *title = "Wi-Fi off";
    const char *detail = "No active connection.";
    switch (state) {
    case D3_WIFI_CONNECTING:
        title = "Connecting";
        detail = "Using the network saved in Menu.";
        break;
    case D3_WIFI_ONLINE:
        title = "Connected";
        detail = "IPv4 address assigned.";
        break;
    case D3_WIFI_NOT_CONFIGURED:
        title = "No saved network";
        detail = "Open Menu, then START > Wi-Fi.";
        break;
    case D3_WIFI_DISCONNECTED:
        title = "Disconnected";
        detail = "Check the network in Menu > Wi-Fi.";
        break;
    }
    d3_3ds_begin_frame(bg, bg);
    d3_text(D3_TOP, 24, 23, 2, text, "Wi-Fi");
    d3_fill_rect(D3_TOP, 20, 64, 360, 110, D3_RGB(35, 44, 65));
    d3_fill_circle(D3_TOP, 41, 96, 5, state == D3_WIFI_ONLINE ? mint : gray);
    d3_text(D3_TOP, 58, 88, 2, text, title);
    d3_text(D3_TOP, 37, 132, 1, gray, detail);
    d3_text(D3_BOTTOM, 20, 211, 1, gray, "B  Back");
    d3_present();
    static int last = -1;
    if (last != state) {
        d3_debug_log("Wi-Fi status ");
        d3_debug_log(title);
        d3_debug_log("\n");
        last = state;
    }
}

int main(void) {
    draw(D3_WIFI_CONNECTING);
    (void)d3_3ds_wifi_open_saved(back);
    int state = d3_3ds_wifi_status();
    while (!back()) {
        if (state == D3_WIFI_ONLINE || state == D3_WIFI_CONNECTING) {
            if (d3_net_poll(NULL, 0, 0) < 0) {
                d3_3ds_wifi_close();
                state = D3_WIFI_DISCONNECTED;
            } else {
                state = d3_3ds_wifi_status();
            }
        }
        draw(state);
    }
    d3_3ds_wifi_close();
    return 0;
}

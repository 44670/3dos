// SPDX-License-Identifier: GPL-3.0-only
// A poll-only client pulls the radio archive through the debug SDK wrapper.
#include <3dos.h>
#include <d3_net.h>

int main(void) {
    d3_pollfd fd = {.fd = 42, .events = D3_POLLIN};
    (void)d3_3ds_peek_buttons();
    if (d3_net_poll(&fd, 1, 7) != D3_NET_OFFLINE)
        return 1;
    d3_debug_log("PASS offline poll\n");
    return 0;
}

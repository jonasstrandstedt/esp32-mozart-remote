#pragma once
#include <stdbool.h>

// Join the saved network. Returns false if none is saved or another is wanted (then start the portal).
bool wifi_start(void);
void wifi_wait_connected(void);
bool wifi_is_connected(void);
const char *wifi_ssid(void);
int wifi_signal(void);      // dBm, 0 if not connected
int wifi_drops(int *reason); // times disconnected since start, and the latest reason
void wifi_lifted(void);      // the remote was moved, perhaps to another room
// To be called regularly. When weak and not in use, moves to a clearly stronger access point.
// At rest, Wi-Fi naps between messages.
void wifi_check(bool in_use, bool rest);
bool wifi_is_saved(void);
void wifi_setup_and_restart(void); // to choose another network; the saved one is kept until then

// Setup mode: opens our own network with a page for choosing the home Wi-Fi.
// Restarts the remote once a network has been saved.
void portal_start(char ssid[33], char password[16]);

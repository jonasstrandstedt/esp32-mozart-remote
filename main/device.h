// A B&O product on the network that the remote can control.
#pragma once

#define DEVICES_MAX 8

typedef struct {
    char name[48];    // as set in the B&O app
    char host[48];    // mDNS host name, which stays the same when renamed or given a new address
    char address[16]; // IPv4
} device_t;

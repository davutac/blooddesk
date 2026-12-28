// What BloodDesk and its virtual monitor say to each other. The monitor is there for as long as someone
// keeps wishing for it: a program that crashes leaves none behind.
#pragma once
#include <stdint.h>

#define BD_MONITOR_HARDWARE L"Root\\BloodDeskMonitor"
// How Windows names the monitor in device paths: maker BLD, product 1.
#define BD_MONITOR_NAME L"#BLD0001#"
// {6C1B3F0E-52A7-4C0E-9B41-3D0F6E2A8C57}, the interface of the device.
#define BD_MONITOR_INTERFACE {0x6C1B3F0E, 0x52A7, 0x4C0E, {0x9B, 0x41, 0x3D, 0x0F, 0x6E, 0x2A, 0x8C, 0x57}}
// Takes a BdWish. Needs a handle for reading and writing.
#define BD_MONITOR_WISH 0x22E000u
// A wish holds this long, in milliseconds.
#define BD_MONITOR_HOLD 4000u

typedef struct {
    uint32_t w, h, hz; // no width: take it away
} BdWish;

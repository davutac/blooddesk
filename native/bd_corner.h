// The button that leaves full screen: where it is, when it shows and how it looks. It comes with full screen,
// and again when the mouse goes to the top right corner. It sits right under that corner, because programs on
// the remote computer have their own close button in it. All sizes are in points, and y grows downwards.
#pragma once
#include <math.h>

#define BD_CORNER_SIZE 32.0
#define BD_CORNER_ROUND 8.0
#define BD_CORNER_RIGHT 12.0 // from the edges of the screen
#define BD_CORNER_TOP 48.0
#define BD_CORNER_WIDE 72.0  // of the corner. It is as high as the button is low
#define BD_CORNER_FIRST 3.0  // how long it stays, in seconds: when full screen starts,
#define BD_CORNER_STAY 1.5   // and once the mouse has left
#define BD_CORNER_IN 0.12    // to appear and to go
#define BD_CORNER_OUT 0.2

#define BD_CORNER_INK 0xE3E4E6
#define BD_CORNER_EDGE 0x3A3A3D
#define BD_CORNER_LINE 1.2 // how thick the icon is
// How it looks at rest, under the mouse and while it is pressed.
static const struct {
    unsigned color;
    double cover;
} BD_CORNER_LOOK[3] = {{0x0F0F11, 0.82}, {0x2A2A2D, 0.94}, {0x3A3A3D, 0.94}};

// The icon: four corners that point inwards, on a grid of 16 in the middle of the button. Its lines
// lie in the middle of a pixel, or they would look blurred on ordinary screens.
#define BD_CORNER_GRID 16.0
static const double BD_CORNER_ICON[4][3][2] = {
    {{5.5, 2.0}, {5.5, 5.5}, {2.0, 5.5}}, {{10.5, 2.0}, {10.5, 5.5}, {14.0, 5.5}}, {{5.5, 14.0}, {5.5, 10.5}, {2.0, 10.5}}, {{10.5, 14.0}, {10.5, 10.5}, {14.0, 10.5}},
};

// Whether the mouse, that far from the right and the top edge, is where it brings the button. Once the button
// shows, the way down to it belongs to that place too.
static inline int bd_in_corner(double right, double top, int shown) {
    return right >= 0 && top >= 0 && right < BD_CORNER_WIDE && top < BD_CORNER_TOP + (shown ? BD_CORNER_SIZE + BD_CORNER_RIGHT : 0);
}

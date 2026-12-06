/* T14C evidence helper: dump the X display as a binary PPM (P6) on stdout.
 * Captures the whole root window of an isolated Xvfb display; the Python runner
 * converts it to PNG. Not part of the product.
 */
#include <stdio.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>

int main(void) {
    Display* display = XOpenDisplay(NULL);
    if (!display) return 3;
    const int screen = DefaultScreen(display);
    Window root = DefaultRootWindow(display);
    const int width = DisplayWidth(display, screen);
    const int height = DisplayHeight(display, screen);
    XImage* image = XGetImage(display, root, 0, 0, (unsigned)width, (unsigned)height, AllPlanes, ZPixmap);
    if (!image) { XCloseDisplay(display); return 4; }
    printf("P6\n%d %d\n255\n", width, height);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const unsigned long pixel = XGetPixel(image, x, y);
            const unsigned char rgb[3] = {(unsigned char)((pixel >> 16) & 0xff),
                                          (unsigned char)((pixel >> 8) & 0xff),
                                          (unsigned char)(pixel & 0xff)};
            fwrite(rgb, 1, 3, stdout);
        }
    }
    XDestroyImage(image);
    XCloseDisplay(display);
    return 0;
}

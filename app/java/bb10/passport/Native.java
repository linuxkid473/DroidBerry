package bb10.passport;

import android.view.Surface;

/** The runtime that BB10's own programs run on. */
final class Native {
    static { System.loadLibrary("bb10"); }
    interface Progress { boolean progress(int percent, String text); }
    /** width and height of the BB10 display; touch: a phone without a keyboard, such as the Z10. */
    static native void start(String root, int width, int height, boolean touch);
    static native void surface(Surface s);
    /** event: 0 down, 1 move, 2 up. Display pixels of BB10; y may reach into the bezel below. */
    static native void touch(int event, int finger, int x, int y);
    /** Height of BB10's on-screen keyboard in display pixels, 0 while it is down. */
    static native int keyboard();
    static native void key(int sym, int cap, int mods, boolean down, boolean repeat);
    static native void battery(int level, int state);
    /** 0 offline, 1 Wi-Fi, 2 mobile. */
    static native void network(int kind);
    static native boolean awake();
    static native String importImage(int fd, String root, Progress p);
    private Native() {}
}

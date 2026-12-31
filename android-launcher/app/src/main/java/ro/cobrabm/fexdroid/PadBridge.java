package ro.cobrabm.fexdroid;

import android.os.Handler;
import android.os.Looper;
import android.view.InputDevice;
import android.view.KeyEvent;
import android.view.MotionEvent;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.LinkedHashSet;
import java.util.Set;

/** Android gamepad events -> gow3port's atomic pad-state file, without /dev/input permissions. */
final class PadBridge {
    private final File state;
    private boolean swapFaceButtons;
    private final Handler handler = new Handler(Looper.getMainLooper());
    private final Set<String> keys = new LinkedHashSet<>();
    private final Set<String> virtualKeys = new LinkedHashSet<>();
    private int lx=128, ly=128, rx=128, ry=128, l2, r2, hatX, hatY;
    private int virtualLx=128, virtualLy=128, virtualRx=128, virtualRy=128, virtualL2, virtualR2;
    private boolean virtualLeftActive, virtualRightActive;
    private boolean queued;
    // How often each button went down: the game sees a tap that is over before it looks (src/runtime_pad.c).
    private final java.util.Map<String,Integer> presses=new java.util.TreeMap<>();
    private Set<String> down=new LinkedHashSet<>();
    private String written="";
    private final Object lock=new Object();
    private String next;
    private final Thread writer=new Thread(this::publish,"2K23-pad");

    PadBridge(File state) { this.state=state; writer.setDaemon(true); writer.setPriority(Thread.MAX_PRIORITY); writer.start(); reset(); }

    void setSwapFaceButtons(boolean enabled) { reset(); swapFaceButtons=enabled; }

    private String name(KeyEvent e) {
        // Thor's Linux scancodes were verified against its printed Nintendo positions.
        // The kernel's driver for PlayStation controllers calls triangle 307 and square 308, the other way round than those
        // of Xbox pads. Android's own table for these controllers knows that, so its key codes count for them.
        if (!playStation(e.getDevice())) switch (e.getScanCode()) {
            case 304: return "cross"; case 305: return "circle";
            case 307: return swapFaceButtons ? "triangle" : "square";
            case 308: return swapFaceButtons ? "square" : "triangle";
            case 310: return "l1"; case 311: return "r1";
            case 312: return "l2"; case 313: return "r2";
            case 314: return "touchpad"; case 315: return "options";
            case 317: return "l3"; case 318: return "r3";
        }
        switch (e.getKeyCode()) {
            case KeyEvent.KEYCODE_BUTTON_A: return "cross";
            case KeyEvent.KEYCODE_BUTTON_B: return "circle";
            case KeyEvent.KEYCODE_BUTTON_X: return swapFaceButtons ? "triangle" : "square";
            case KeyEvent.KEYCODE_BUTTON_Y: return swapFaceButtons ? "square" : "triangle";
            case KeyEvent.KEYCODE_BUTTON_L1: return "l1";
            case KeyEvent.KEYCODE_BUTTON_R1: return "r1";
            case KeyEvent.KEYCODE_BUTTON_L2: return "l2";
            case KeyEvent.KEYCODE_BUTTON_R2: return "r2";
            case KeyEvent.KEYCODE_BUTTON_THUMBL: return "l3";
            case KeyEvent.KEYCODE_BUTTON_THUMBR: return "r3";
            case KeyEvent.KEYCODE_BUTTON_START: return "options";
            case KeyEvent.KEYCODE_BUTTON_SELECT: return "touchpad";
            case KeyEvent.KEYCODE_DPAD_UP: return "up";
            case KeyEvent.KEYCODE_DPAD_DOWN: return "down";
            case KeyEvent.KEYCODE_DPAD_LEFT: return "left";
            case KeyEvent.KEYCODE_DPAD_RIGHT: return "right";
            default: return null;
        }
    }

    private static boolean playStation(InputDevice device) { return device!=null && playStation(device.getVendorId()); }
    static boolean playStation(int vendor) { return vendor==0x054c; }

    boolean key(KeyEvent e) {
        String name=name(e);
        if (name==null) return false;
        if (e.getAction()==KeyEvent.ACTION_DOWN) keys.add(name);
        else if (e.getAction()==KeyEvent.ACTION_UP) keys.remove(name);
        // Publish button transitions immediately; the runtime samples at 20 ms intervals.
        write();
        return true;
    }

    boolean motion(MotionEvent e) {
        if (!e.isFromSource(InputDevice.SOURCE_JOYSTICK)) return false;
        lx=stick(e.getAxisValue(MotionEvent.AXIS_X));
        ly=stick(e.getAxisValue(MotionEvent.AXIS_Y));
        rx=stick(e.getAxisValue(MotionEvent.AXIS_Z));
        ry=stick(e.getAxisValue(MotionEvent.AXIS_RZ));
        l2=trigger(Math.max(e.getAxisValue(MotionEvent.AXIS_LTRIGGER),e.getAxisValue(MotionEvent.AXIS_BRAKE)));
        r2=trigger(Math.max(e.getAxisValue(MotionEvent.AXIS_RTRIGGER),e.getAxisValue(MotionEvent.AXIS_GAS)));
        hatX=Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_X));
        hatY=Math.round(e.getAxisValue(MotionEvent.AXIS_HAT_Y));
        if (!queued) { queued=true; handler.postDelayed(() -> { queued=false; write(); },8); }
        return true;
    }

    /** Whether a stick, a trigger or the direction pad of the controller is really in use. */
    boolean moved() {
        return Math.max(Math.max(Math.abs(lx-128),Math.abs(ly-128)),Math.max(Math.abs(rx-128),Math.abs(ry-128)))>30 || l2>30 || r2>30 || hatX!=0 || hatY!=0;
    }

    private static int stick(float v) { return Math.abs(v)<0.06f ? 128 : Math.max(0,Math.min(255,Math.round((v+1)*127.5f))); }
    private static int trigger(float v) { return Math.max(0,Math.min(255,Math.round(v*255))); }

    void virtual(Set<String> buttons, int leftX, int leftY, int rightX, int rightY,
                 boolean leftActive, boolean rightActive, int leftTrigger, int rightTrigger) {
        virtualKeys.clear(); virtualKeys.addAll(buttons);
        virtualLx=leftX; virtualLy=leftY; virtualRx=rightX; virtualRy=rightY;
        virtualLeftActive=leftActive; virtualRightActive=rightActive;
        virtualL2=leftTrigger; virtualR2=rightTrigger;
        write();
    }

    void reset() {
        keys.clear(); lx=ly=rx=ry=128; l2=r2=hatX=hatY=0;
        virtualKeys.clear(); virtualLx=virtualLy=virtualRx=virtualRy=128;
        virtualL2=virtualR2=0; virtualLeftActive=virtualRightActive=false;
        write();
    }

    private void write() {
        StringBuilder text=new StringBuilder();
        Set<String> all=new LinkedHashSet<>(keys); all.addAll(virtualKeys);
        int leftTrigger=Math.max(l2,virtualL2), rightTrigger=Math.max(r2,virtualR2);
        for (String key:all) {
            if ((key.equals("l2") && leftTrigger>0) || (key.equals("r2") && rightTrigger>0)) continue;
            text.append(key).append(' ');
        }
        if (hatX<0) { text.append("left "); all.add("left"); } if (hatX>0) { text.append("right "); all.add("right"); }
        if (hatY<0) { text.append("up "); all.add("up"); } if (hatY>0) { text.append("down "); all.add("down"); }
        for (String key:all) if (!down.contains(key)) presses.merge(key.startsWith("touchpad") ? "touchpad" : key,1,Integer::sum);
        down=all;
        text.append("lx=").append(virtualLeftActive ? virtualLx : lx)
            .append(" ly=").append(virtualLeftActive ? virtualLy : ly)
            .append(" rx=").append(virtualRightActive ? virtualRx : rx)
            .append(" ry=").append(virtualRightActive ? virtualRy : ry)
            .append(" l2=").append(leftTrigger).append(" r2=").append(rightTrigger);
        presses.forEach((key,count) -> text.append(" +").append(key).append('=').append(count));
        text.append('\n');
        if (text.toString().equals(written)) return; // a finger that trembles on a button changes nothing
        written=text.toString();
        synchronized (lock) { next=written; lock.notify(); }
    }

    /** The phone's storage may keep a write waiting for seconds while the game loads, and the thread of the screen must not wait with
     *  it: after five seconds Android calls the app "not responding". The counts in the text say what happened in between. */
    private void publish() {
        File temp=new File(state.getPath()+".tmp");
        String done=null;
        while (true) {
            String text;
            synchronized (lock) {
                while (next==null || next.equals(done)) try { lock.wait(); } catch (InterruptedException stop) { return; }
                text=next;
            }
            done=text;
            try {
                state.getParentFile().mkdirs();
                try (FileOutputStream out=new FileOutputStream(temp)) { out.write(text.getBytes(StandardCharsets.US_ASCII)); }
                if (!temp.renameTo(state)) throw new java.io.IOException("Cannot publish controller state");
            } catch (java.io.IOException ex) { android.util.Log.e("WWE 2K19", "Controller bridge",ex); }
        }
    }
    void stop() { writer.interrupt(); }
}

package ro.cobrabm.fexdroid;

import android.content.Context;
import android.media.AudioAttributes;
import android.os.SystemClock;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.system.Os;
import android.view.InputDevice;
import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.io.RandomAccessFile;

/** The vibration of the game: src/runtime_pad.c writes the strength of the controller's two motors (heavy, light) into a pipe, and
 *  the controller that is used shakes, or the phone itself with the touch controls. */
final class Rumble {
    static final String[] LEVELS={"Off","Soft","Strong"};
    private static final int[] PERCENT={0,45,100};
    private static final int LONGEST=1000, GAP=40; // ms: the game repeats what goes on; a motor cannot follow faster changes
    private static final AudioAttributes GAME=new AudioAttributes.Builder().setUsage(AudioAttributes.USAGE_GAME)
        .setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build();
    private final Context context;
    private final File fifo;
    private volatile RandomAccessFile pipe;
    private volatile boolean running,quiet;
    private volatile int level,controller=-1; // the controller in use, -1: the screen
    private Vibrator shaking;
    private int strength;
    private long changed;

    Rumble(Context context,File fifo) {
        this.context=context; this.fifo=fifo;
        level=level(context);
    }
    static int level(Context context) {
        return Math.max(0,Math.min(2,context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getInt("vibration",2)));
    }
    /** Off, soft, strong; the player feels the new one. */
    void next() {
        level=(level+1)%LEVELS.length;
        context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putInt("vibration",level).apply();
        if (level==0) play(0,0); else once(200,120);
    }
    void controller(int id) { controller=id; }
    /** While the menu is open or the game is not on the screen. */
    void quiet(boolean on) { quiet=on; if (on) play(0,0); }

    void start() {
        if (running) return;
        running=true;
        Thread thread=new Thread(this::run,"WWE 2K23-rumble"); thread.setDaemon(true); thread.start();
    }
    void stop() {
        running=false; quiet(true);
        RandomAccessFile p=pipe;
        if (p!=null) try { p.write(new byte[2]); } catch (IOException ignored) { /* the thread ends with the app */ }
    }
    private void run() {
        try {
            if (!fifo.exists()) Os.mkfifo(fifo.getPath(),0600);
            // Both directions, as the game: neither end ever waits for the other.
            try (RandomAccessFile both=new RandomAccessFile(fifo,"rw"); FileInputStream in=new FileInputStream(both.getFD())) {
                pipe=both;
                byte[] motors=new byte[64];
                while (running) {
                    int n=in.read(motors);
                    if (n>=2 && running) { n-=n%2; play(motors[n-2]&255,motors[n-1]&255); } // the newest counts
                }
            }
        } catch (Exception ex) { android.util.Log.w("WWE 2K23","No vibration",ex); }
        pipe=null;
    }

    /** 0 to 255: the light motor is felt less than the heavy one; what is too weak to feel is nothing. */
    static int strength(int heavy,int light,int level) {
        int felt=Math.max(heavy,light*7/10)*PERCENT[level]/100;
        return felt<10 ? 0 : Math.max(30,Math.min(255,felt));
    }
    private synchronized void once(int heavy,int ms) {
        Vibrator v=vibrator();
        if (v!=null) shake(v,strength(heavy,0,level),ms);
    }
    private synchronized void play(int heavy,int light) {
        int now=quiet ? 0 : strength(heavy,light,level);
        long time=SystemClock.uptimeMillis();
        if (now==0) {
            if (strength!=0 && shaking!=null) shaking.cancel();
            strength=0; return;
        }
        if (strength!=0 && time-changed<GAP) return;
        Vibrator v=vibrator();
        if (v==null) return;
        if (shaking!=null && shaking!=v && strength!=0) shaking.cancel();
        shaking=v; strength=now; changed=time;
        shake(v,now,LONGEST);
    }
    private static void shake(Vibrator v,int strength,int ms) {
        try {
            v.vibrate(VibrationEffect.createOneShot(ms,v.hasAmplitudeControl() ? strength : VibrationEffect.DEFAULT_AMPLITUDE),GAME);
        } catch (RuntimeException ex) { android.util.Log.w("WWE 2K23","Vibration refused",ex); }
    }
    @SuppressWarnings("deprecation") // the managers of Android 12 give the same ones
    private Vibrator vibrator() {
        InputDevice device=controller<0 ? null : InputDevice.getDevice(controller);
        Vibrator own=device==null ? null : device.getVibrator();
        if (own!=null && own.hasVibrator()) return own;
        Vibrator phone=(Vibrator)context.getSystemService(Context.VIBRATOR_SERVICE);
        return phone!=null && phone.hasVibrator() ? phone : null;
    }
}

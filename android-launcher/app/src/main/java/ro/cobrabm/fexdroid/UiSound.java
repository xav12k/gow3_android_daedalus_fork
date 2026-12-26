package ro.cobrabm.fexdroid;

import android.content.Context;
import android.media.AudioAttributes;
import android.media.SoundPool;

import com.gow3.android.R;

/** The sounds of the launcher's and the game menu's buttons. Only buttons call this: a tap next to one is silent. */
public final class UiSound {
    private static final String KEY="ui_sounds";
    private static SoundPool pool;
    private static int tap,bell;
    private UiSound() {}

    /** Loads both sounds, so that the first button is not silent. */
    public static synchronized void prepare(Context context) {
        if (pool!=null) return;
        Context app=context.getApplicationContext();
        pool=new SoundPool.Builder().setMaxStreams(3).setAudioAttributes(new AudioAttributes.Builder()
            .setUsage(AudioAttributes.USAGE_GAME).setContentType(AudioAttributes.CONTENT_TYPE_SONIFICATION).build()).build();
        tap=pool.load(app,R.raw.ui_tap,1);
        bell=pool.load(app,R.raw.ui_bell,1);
    }
    public static boolean enabled(Context context) {
        return context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getBoolean(KEY,true);
    }
    public static void setEnabled(Context context,boolean on) {
        context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putBoolean(KEY,on).apply();
    }
    public static void tap(Context context) { play(context,false); }
    public static void bell(Context context) { play(context,true); }

    private static synchronized void play(Context context,boolean ring) {
        if (!enabled(context)) return;
        prepare(context);
        float volume=ring ? 0.8f : 0.6f;
        pool.play(ring ? bell : tap,volume,volume,1,0,1f);
    }
}

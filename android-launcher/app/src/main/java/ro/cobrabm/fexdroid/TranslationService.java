package ro.cobrabm.fexdroid;

import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.app.Service;
import android.content.Context;
import android.content.Intent;
import android.os.IBinder;
import android.os.PowerManager;

/**
 * Keeps the app at work while the game is translated once (scripts/native_code.py): without it the phone slows an app down, stops it or
 * ends it as soon as another one is in front. Shows how far it is.
 */
public final class TranslationService extends Service {
    private static final String CHANNEL="translation", TEXT="text", PERCENT="percent";
    private static final int ID=17;
    private PowerManager.WakeLock awake;

    /** Shows the progress, and starts the service when it does not run. Never throws: the translation goes on without it. */
    static void show(Context context, int percent, String text) {
        try {
            context.startForegroundService(new Intent(context,TranslationService.class).putExtra(PERCENT,percent).putExtra(TEXT,text));
        } catch (RuntimeException e) { android.util.Log.w("Translation","no service",e); }
    }
    static void end(Context context) {
        try { context.stopService(new Intent(context,TranslationService.class)); }
        catch (RuntimeException e) { android.util.Log.w("Translation","no service",e); }
    }

    @Override public int onStartCommand(Intent intent, int flags, int id) {
        NotificationManager manager=getSystemService(NotificationManager.class);
        manager.createNotificationChannel(new NotificationChannel(CHANNEL,"Translating the game",NotificationManager.IMPORTANCE_LOW));
        int percent=intent==null ? 0 : intent.getIntExtra(PERCENT,0);
        String text=intent==null ? null : intent.getStringExtra(TEXT);
        Intent back=new Intent(this,GameActivity.class).addFlags(Intent.FLAG_ACTIVITY_REORDER_TO_FRONT|Intent.FLAG_ACTIVITY_SINGLE_TOP);
        startForeground(ID,new Notification.Builder(this,CHANNEL)
            .setSmallIcon(getResources().getIdentifier("ic_chip","drawable",getPackageName()))
            .setContentTitle("Translating the game: "+percent+" %")
            .setContentText(text)
            .setProgress(100,percent,false)
            .setOngoing(true).setOnlyAlertOnce(true)
            .setContentIntent(PendingIntent.getActivity(this,0,back,PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE))
            .build());
        if (awake==null) {
            awake=getSystemService(PowerManager.class).newWakeLock(PowerManager.PARTIAL_WAKE_LOCK,"volvision:translation");
            awake.setReferenceCounted(false);
        }
        awake.acquire(2*60*60*1000L);
        return START_NOT_STICKY;
    }
    @Override public void onDestroy() { if (awake!=null) awake.release(); super.onDestroy(); }
    @Override public IBinder onBind(Intent intent) { return null; }
}

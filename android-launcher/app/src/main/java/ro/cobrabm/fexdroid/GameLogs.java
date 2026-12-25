package ro.cobrabm.fexdroid;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;

/** The log files of the game: android-game.log is the newest start, android-game-1.log the one before, and so on.
 *  Plain Java, so that the tests can run it. */
public final class GameLogs {
    public static final String NEWEST="android-game.log";
    public static final int OLDER=4;
    private GameLogs() {}
    public static File file(File folder,int age) { return new File(folder,age==0 ? NEWEST : "android-game-"+age+".log"); }
    /** Before a new start: every log becomes one start older, the oldest goes. */
    public static void keepOlder(File folder) {
        File newest=file(folder,0);
        if (!newest.isFile() || newest.length()==0) return;
        file(folder,OLDER).delete();
        for (int age=OLDER-1;age>=0;--age) {
            File log=file(folder,age);
            if (log.isFile() && !log.renameTo(file(folder,age+1))) log.delete();
        }
    }
    /** A status line of the game with the free memory of the phone behind it, other lines as they are. */
    public static String withMemory(String line,File meminfo) {
        if (!line.startsWith("Status: ") || !line.contains(" frames per second")) return line;
        long total=-1, free=-1, swap=-1;
        try (BufferedReader r=new BufferedReader(new FileReader(meminfo))) {
            for (String s; (s=r.readLine())!=null;) {
                if (s.startsWith("MemTotal:")) total=mebibytes(s);
                else if (s.startsWith("MemAvailable:")) free=mebibytes(s);
                else if (s.startsWith("SwapFree:")) swap=mebibytes(s);
            }
        } catch (Exception ignored) { return line; }
        return free<0 ? line : line+", phone memory free: "+free+(total<0 ? "" : " of "+total)+" MiB"+(swap<0 ? "" : " and "+swap+" MiB swap");
    }
    private static long mebibytes(String line) {
        try { return Long.parseLong(line.replaceAll("[^0-9]",""))/1024; } catch (NumberFormatException ex) { return -1; }
    }
    /** ApplicationExitInfo.REASON_* in words. */
    public static String reason(int reason) {
        String[] names={"unknown","it ended itself","a signal","low memory of the phone","a crash","a native crash","not responding",
            "initialization failure","a permission change","too much resource use","the user","the user stopped it","a dependency died",
            "other","frozen","package change","package update"};
        return reason>=0 && reason<names.length ? names[reason] : "reason "+reason;
    }
}

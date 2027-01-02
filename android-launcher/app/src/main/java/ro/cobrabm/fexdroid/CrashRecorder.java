package ro.cobrabm.fexdroid;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.io.PrintWriter;
import java.text.SimpleDateFormat;
import java.util.Date;
import java.util.Locale;

/** What is still there after the app is gone: logs/recorder.txt holds the memory of the phone and of the app once a
 *  second (recorder-1.txt: the start before), logs/logcat.txt what Android itself printed about the app. A match
 *  crash on a Mali phone left nothing in the game log. Plain Java. */
final class CrashRecorder {
    private static PrintWriter out;
    private static Process logcat;
    private static int run;
    private CrashRecorder() {}

    static synchronized void start(File logs,Process game) {
        logs.mkdirs();
        try {
            if (logcat==null) logcat=new ProcessBuilder("logcat","-v","threadtime","-f",
                new File(logs,"logcat.txt").getPath(),"-r","1024","-n","2").redirectErrorStream(true).start();
        } catch (IOException ignored) {}
        if (out!=null) out.close();
        final File file=new File(logs,"recorder.txt");
        if (file.length()>0) file.renameTo(new File(logs,"recorder-1.txt"));
        try { out=new PrintWriter(new FileWriter(file)); } catch (IOException ex) { out=null; return; }
        final int mine=++run;
        note("start");
        Thread thread=new Thread(() -> {
            while (current(mine) && game.isAlive()) {
                note(memory());
                try { Thread.sleep(1000); } catch (InterruptedException ex) { return; }
            }
            if (current(mine)) note("the game process has ended");
        },"2K23 recorder");
        thread.setDaemon(true);
        thread.start();
    }

    private static synchronized boolean current(int mine) { return mine==run; }

    /** One line with the time, on disk at once. */
    static synchronized void note(String text) {
        if (out==null) return;
        out.println(new SimpleDateFormat("HH:mm:ss.SSS",Locale.US).format(new Date())+" "+text);
        out.flush();
    }

    private static String memory() {
        long free=value(new File("/proc/meminfo"),"MemAvailable:"), swap=value(new File("/proc/meminfo"),"SwapFree:");
        long held=0, swapped=0;
        int count=0;
        File[] all=new File("/proc").listFiles((folder,name) -> name.matches("\\d+"));
        if (all!=null) for (File process : all) {
            File status=new File(process,"status"); // only the app's own processes can be read
            long resident=value(status,"VmRSS:");
            if (resident<0) continue;
            ++count; held+=resident; swapped+=Math.max(0,value(status,"VmSwap:"));
        }
        return "phone free "+free/1024+" MiB, swap free "+swap/1024+" MiB, app holds "+held/1024+" MiB and "
            +swapped/1024+" MiB swapped in "+count+" processes";
    }

    /** The number behind a name in a /proc file, in KiB; -1 when it cannot be read. */
    private static long value(File file,String name) {
        try (BufferedReader r=new BufferedReader(new FileReader(file))) {
            for (String line; (line=r.readLine())!=null;)
                if (line.startsWith(name)) return Long.parseLong(line.replaceAll("[^0-9]",""));
        } catch (Exception ignored) {}
        return -1;
    }
}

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
    /** How warm the phone is and what it does about it, behind every third status line: a phone that slows itself
     *  down looks like a slow game otherwise. battery: tenths of a degree; status: PowerManager.THERMAL_STATUS_*. */
    public static String heat(int battery,boolean charging,int status,String clocks) {
        String[] levels={"normal","light","moderate","severe","critical","emergency","shutdown"};
        return "Status: battery "+(battery<=0 ? "?" : battery/10+"."+battery%10)+" C"+(charging ? ", charging" : "")
            +", heat level "+(status>=0 && status<levels.length ? levels[status] : "?")+(clocks.isEmpty() ? "" : ", "+clocks);
    }
    /** The clocks of the processor's groups of cores: now, the highest the phone allows at the moment, the highest there is.
     *  cpufreq: /sys/devices/system/cpu/cpufreq; gpu: /sys/class/kgsl/kgsl-3d0. What cannot be read is left out. */
    public static String clocks(File cpufreq,File gpu) {
        StringBuilder text=new StringBuilder();
        File[] groups=cpufreq.listFiles((folder,name) -> name.startsWith("policy"));
        if (groups!=null) {
            java.util.Arrays.sort(groups);
            for (File group : groups) {
                long now=number(new File(group,"scaling_cur_freq")), allowed=number(new File(group,"scaling_max_freq")), highest=number(new File(group,"cpuinfo_max_freq"));
                if (now<0 && allowed<0) continue;
                text.append(text.length()==0 ? "processor MHz " : " / ").append(now<0 ? "?" : ""+now/1000)
                    .append(" (allowed ").append(allowed<0 ? "?" : ""+allowed/1000).append(" of ").append(highest<0 ? "?" : ""+highest/1000).append(")");
            }
        }
        long clock=number(new File(gpu,"gpuclk")), most=number(new File(gpu,"max_gpuclk")), busy=number(new File(gpu,"gpu_busy_percentage"));
        if (clock>=0) text.append(text.length()==0 ? "" : ", ").append("graphics MHz ").append(clock/1000000).append(most<0 ? "" : " (allowed "+most/1000000+")");
        if (busy>=0) text.append(text.length()==0 ? "" : ", ").append("graphics busy ").append(busy).append("%");
        return text.toString();
    }
    private static long number(File file) {
        try (BufferedReader r=new BufferedReader(new FileReader(file))) {
            String line=r.readLine();
            return line==null ? -1 : Long.parseLong(line.replaceAll("[^0-9]",""));
        } catch (Exception ignored) { return -1; }
    }
    /** Where the app stood when Android called it "not responding": the threads of the screen out of the phone's own report. */
    public static String stuckAt(BufferedReader report) throws java.io.IOException {
        StringBuilder text=new StringBuilder();
        int left=0;
        for (String line; (line=report.readLine())!=null;) {
            if (line.startsWith("\"")) {
                String name=line.substring(1,Math.max(1,line.indexOf('"',1)));
                left=name.equals("main") ? 40 : name.equals("RenderThread") || name.startsWith("2K23") || name.startsWith("WWE 2K23") ? 14 : 0;
            } else if (line.trim().isEmpty()) left=0;
            if (left<=0 || line.startsWith("  | ") && !line.contains("state=")) continue;
            --left;
            text.append("  stuck: ").append(line.length()>180 ? line.substring(0,180) : line).append('\n');
        }
        return text.toString();
    }
    /** ApplicationExitInfo.REASON_* in words. */
    public static String reason(int reason) {
        String[] names={"unknown","it ended itself","a signal","low memory of the phone","a crash","a native crash","not responding",
            "initialization failure","a permission change","too much resource use","the user","the user stopped it","a dependency died",
            "other","frozen","package change","package update"};
        return reason>=0 && reason<names.length ? names[reason] : "reason "+reason;
    }
}

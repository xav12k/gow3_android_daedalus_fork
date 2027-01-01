package ro.cobrabm.fexdroid;

import android.content.Context;
import android.net.Uri;
import android.os.Build;
import com.gow3.android.R;
import org.json.JSONObject;
import java.io.*;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.*;

/** Launcher selection and launch environment for the Bionic ICD/HAL loader. */
public final class GpuDriverManager {
    private GpuDriverManager() {}

    // Mali test build: PanVK, the open Vulkan driver for Mali, comes with the app (tools/android/bionic/fetch_panvk.sh,
    // the same packages and SHA-256 sums as erickmendes22's GoW3 Mali work). 26.3.1 is the automatic one: it covers every
    // Mali (G57 too); 3.2, for G610 and newer, can be chosen.
    public static final String PANVK_ZIP="PanVK-android-v3.2-universal-2a9358a.zip";
    public static final String PANVK_SHA256="68d4eccc1442cb0bef08228c90127388e68bf6087898abc492c717b9a06ca61f";
    public static final String PANVK_NEXT_ZIP="Mesa-PanVK-Android-v26.3.1-795ca7ff.adpkg.zip";
    public static final String PANVK_NEXT_SHA256="0c61ef0cdd5c9314715c4a0cc34a5929dbd727ce7a30545b947577e83600b900";
    /** Installs a driver package that comes with the app (MaliGpu.install, set by the activities): true for 26.3.1. */
    public interface Bundled { DriverArchive.Installed install(Context context,boolean next) throws Exception; }
    public static volatile Bundled bundled;
    private static final List<String> FIXED=Arrays.asList("auto","gen8","adreno7xx","system","panvk","panvk-next");

    /** A Mali graphics chip: its kernel driver is there and Adreno's is not. */
    public static boolean maliDevice() { return new File("/dev/mali0").exists() && !adrenoDevice(); }
    public static boolean adrenoDevice() { return new File("/dev/kgsl-3d0").exists(); }
    /** The chip's name as OpenGL ES tells it (MaliGpu.remember stores it), "" when not known. */
    public static String renderer(Context context) {
        return context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("gpu_renderer","");
    }
    /** PanVK 3.2 is made for the Mali chips with a command stream frontend (CSF), G610 and newer. */
    public static boolean csfMali(String renderer) {
        return renderer!=null && java.util.regex.Pattern.compile(
            "(?i).*\\b(?:Mali|Immortalis)[- ]G(?:310|610|615|620|622|625|710|715|720|725|730|925)(?:\\b|[^0-9].*)")
            .matcher(renderer).matches();
    }
    /** PanVK 26.3.1 is one driver for Bifrost, Valhall (G57 too) and the CSF chips; both packages need Android 15. */
    static boolean panvkMali(String renderer) {
        return renderer==null || renderer.isEmpty() ||
            java.util.regex.Pattern.compile("(?i).*\\b(?:Mali|Immortalis)[- ]?G[0-9].*").matcher(renderer).matches();
    }
    private static boolean autoPanvk(Context context) {
        return maliDevice() && Build.VERSION.SDK_INT>=35 && panvkMali(renderer(context)) && bundled!=null &&
            !"1".equals(context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("auto_panvk_broken","0"));
    }
    private static boolean isPanvk(String value) { return "panvk".equals(value) || "panvk-next".equals(value); }
    public static boolean supported(Context context) { return "com.wwe2k23mali.volvisionmods".equals(context.getPackageName()); }
    private static File root(Context context) { return new File(context.getFilesDir(),"gpu-drivers"); }
    public static String selected(Context context) {
        return context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("gpu_driver","auto");
    }
    public static void select(Context context,String value) throws IOException {
        if (!supported(context)) throw new IOException("Custom drivers require the Bionic runtime");
        if (value.startsWith("custom:")) DriverArchive.read(root(context),value.substring(7),Build.VERSION.SDK_INT);
        else if (isPanvk(value)) { if (!maliDevice()) throw new IOException("PanVK needs a Mali graphics chip"); }
        else if (!FIXED.contains(value)) throw new IOException("Invalid driver selection");
        // A choice by hand tries the automatic PanVK again later.
        if (!context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putString("gpu_driver",value)
                .putString("auto_panvk_broken","0").commit())
            throw new IOException("Cannot save driver selection");
    }
    public static List<DriverArchive.Installed> installed(Context context) {
        List<DriverArchive.Installed> result=new ArrayList<>(); File[] files=root(context).listFiles();
        if (files!=null) for (File file:files) if (file.isDirectory() && file.getName().matches("[0-9a-f]{64}") &&
                !file.getName().equals(PANVK_SHA256) && !file.getName().equals(PANVK_NEXT_SHA256)) { // the app's own: listed by name
            try { result.add(DriverArchive.read(root(context),file.getName(),Build.VERSION.SDK_INT)); }
            catch (IOException ignored) { /* Incomplete packages cannot be selected. */ }
        }
        result.sort(Comparator.comparing(d -> d.name,String.CASE_INSENSITIVE_ORDER)); return result;
    }
    public static DriverArchive.Installed importDriver(Context context,Uri uri,String title) throws Exception {
        if (!supported(context)) throw new IOException("Custom drivers require the Bionic runtime");
        DriverArchive.Installed result;
        try (InputStream in=context.getContentResolver().openInputStream(uri)) {
            if (in==null) throw new IOException("Cannot open driver ZIP");
            result=DriverArchive.install(root(context),in,Build.VERSION.SDK_INT,title,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                if (json.getInt("schemaVersion")!=1) throw new IOException("Unsupported driver package schema");
                return new DriverArchive.Metadata(json.getString("name"),json.getString("libraryName"),json.getInt("minApi"));
            });
        }
        select(context,"custom:"+result.id); return result;
    }
    /**
     * A game that ended in a crash, or without Vulkan, before its first picture: an imported driver is the likely reason. The next
     * start takes the automatic one; the import stays in the list. Returns the name of the driver, null when nothing was changed.
     */
    public static String dropBroken(Context context,int code,boolean pictures) {
        String selection=selected(context);
        if (pictures || !(code==4 || code>128 && code!=137 && code!=143)) return null; // 137, 143: stopped from outside
        if ("auto".equals(selection) && "1".equals(context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("last_auto_panvk","0"))) {
            // The automatic PanVK did not work on this phone: the next start uses the phone's own driver.
            context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putString("auto_panvk_broken","1").commit();
            return "PanVK";
        }
        if (isPanvk(selection)) {
            try { select(context,"system"); return "panvk".equals(selection) ? "PanVK 3.2" : "PanVK 26.3.1"; }
            catch (IOException e) { return null; }
        }
        if (!selection.startsWith("custom:")) return null;
        try {
            String name="";
            for (DriverArchive.Installed d:installed(context)) if (selection.equals("custom:"+d.id)) name=d.name;
            select(context,"auto"); return name;
        } catch (IOException e) { return null; }
    }
    public static String error(Context context,Exception error) {
        int message=R.string.gpu_driver_invalid;
        if (error instanceof DriverArchive.Rejected) {
            DriverArchive.Reason reason=((DriverArchive.Rejected)error).reason;
            if (reason==DriverArchive.Reason.WRONG_ABI) message=R.string.gpu_driver_wrong_abi;
            if (reason==DriverArchive.Reason.NEWER_ANDROID) message=R.string.gpu_driver_newer_android;
        }
        return context.getString(message);
    }
    /** Explicit choices never fall back to a different driver after a load failure. */
    public static void configureEnvironment(Context context,Map<String,String> environment) throws IOException {
        String selection=selected(context);
        environment.remove("GOW3_CUSTOM_VULKAN_DRIVER"); environment.remove("GOW3_VULKAN_DRIVER");
        environment.remove("GOW3_GPU_AUTO_REASON");
        // Test build 2 changed the automatic PanVK (3.2 on CSF Mali): a "broken" mark from build 1 is tried again once.
        final var prefs=context.getSharedPreferences("gow3",Context.MODE_PRIVATE);
        if (!"2".equals(prefs.getString("auto_panvk_round","")))
            prefs.edit().putString("auto_panvk_round","2").putString("auto_panvk_broken","0").commit();
        // Test build 4: an imported driver chosen before is set back to Automatic once, so the test runs on the PanVK
        // that comes with the app (3.2 on G610 and newer). The import stays in the list and can be chosen again.
        if (!"4".equals(prefs.getString("mali_driver_round","")) && selection.startsWith("custom:") && maliDevice()) {
            prefs.edit().putString("mali_driver_round","4").putString("gpu_driver","auto").commit();
            selection="auto";
        } else if (!"4".equals(prefs.getString("mali_driver_round",""))) {
            prefs.edit().putString("mali_driver_round","4").commit();
        }
        final boolean auto="auto".equals(selection) && autoPanvk(context);
        context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putString("last_auto_panvk",auto ? "1" : "0").commit();
        if (isPanvk(selection) || auto) {
            // Automatic: PanVK 3.2 on CSF Mali (G610 and newer), erick's tested default; 26.3.1 on older Mali.
            final boolean next=auto ? !csfMali(renderer(context)) : !"panvk".equals(selection);
            try {
                if (bundled==null) throw new IOException("The PanVK driver of the app is not available");
                DriverArchive.Installed driver=bundled.install(context,next);
                DriverArchive.validateLibrary(driver.library);
                environment.put("GOW3_BIONIC_DRIVER","custom");
                environment.put("GOW3_CUSTOM_VULKAN_DRIVER",driver.library.getAbsolutePath());
                environment.put("GOW3_GPU_AUTO_REASON",(next ? "PanVK 26.3.1" : "PanVK 3.2")+(auto ? " (automatic, Mali)" : " (chosen)"));
                return;
            } catch (Exception ex) {
                if (!auto) throw new IOException("The chosen PanVK driver failed",ex);
                environment.put("GOW3_BIONIC_DRIVER","system");
                environment.put("GOW3_GPU_AUTO_REASON","PanVK unavailable ("+ex.getMessage()+"); the phone's own driver");
                return;
            }
        }
        if ("auto".equals(selection) && maliDevice()) {
            environment.put("GOW3_BIONIC_DRIVER","system");
            environment.put("GOW3_GPU_AUTO_REASON","Mali "+renderer(context)+": the phone's own driver"+
                (Build.VERSION.SDK_INT<35 ? " (PanVK needs Android 15)" : " (PanVK did not start the last time)"));
            return;
        }
        if (selection.startsWith("custom:")) {
            DriverArchive.Installed driver=DriverArchive.read(root(context),selection.substring(7),Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(driver.library);
            environment.put("GOW3_BIONIC_DRIVER","custom");
            environment.put("GOW3_CUSTOM_VULKAN_DRIVER",driver.library.getAbsolutePath());
        } else {
            if (!FIXED.contains(selection) || isPanvk(selection)) throw new IOException("Invalid driver selection");
            environment.put("GOW3_BIONIC_DRIVER",selection);
        }
    }
}

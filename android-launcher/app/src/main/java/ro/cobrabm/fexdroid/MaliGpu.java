package ro.cobrabm.fexdroid;

import android.content.Context;
import android.os.Build;
import org.json.JSONObject;
import java.io.File;
import java.io.IOException;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;

/**
 * Mali test build: the name of the graphics chip and the PanVK packages that come with the app.
 * The renderer query and the checked install follow erickmendes22's GoW3 Mali work (GpuDriverManager there).
 */
public final class MaliGpu {
    private MaliGpu() {}

    /** The OpenGL ES renderer, e.g. "Mali-G720-Immortalis MC12", from a 1x1 surface; "" when it cannot be read. */
    static String renderer() {
        android.opengl.EGLDisplay d=android.opengl.EGL14.eglGetDisplay(android.opengl.EGL14.EGL_DEFAULT_DISPLAY);
        if (d==android.opengl.EGL14.EGL_NO_DISPLAY) return "";
        int[] version=new int[2];
        if (!android.opengl.EGL14.eglInitialize(d,version,0,version,1)) return "";
        android.opengl.EGLContext ctx=android.opengl.EGL14.EGL_NO_CONTEXT;
        android.opengl.EGLSurface surface=android.opengl.EGL14.EGL_NO_SURFACE;
        try {
            int[] configAttrs={android.opengl.EGL14.EGL_RENDERABLE_TYPE,android.opengl.EGL14.EGL_OPENGL_ES2_BIT,
                android.opengl.EGL14.EGL_SURFACE_TYPE,android.opengl.EGL14.EGL_PBUFFER_BIT,android.opengl.EGL14.EGL_NONE};
            android.opengl.EGLConfig[] configs=new android.opengl.EGLConfig[1];
            int[] count=new int[1];
            if (!android.opengl.EGL14.eglChooseConfig(d,configAttrs,0,configs,0,1,count,0) || count[0]<1 || configs[0]==null) return "";
            int[] ctxAttrs={android.opengl.EGL14.EGL_CONTEXT_CLIENT_VERSION,2,android.opengl.EGL14.EGL_NONE};
            ctx=android.opengl.EGL14.eglCreateContext(d,configs[0],android.opengl.EGL14.EGL_NO_CONTEXT,ctxAttrs,0);
            int[] surfaceAttrs={android.opengl.EGL14.EGL_WIDTH,1,android.opengl.EGL14.EGL_HEIGHT,1,android.opengl.EGL14.EGL_NONE};
            surface=android.opengl.EGL14.eglCreatePbufferSurface(d,configs[0],surfaceAttrs,0);
            if (ctx==android.opengl.EGL14.EGL_NO_CONTEXT || surface==android.opengl.EGL14.EGL_NO_SURFACE ||
                !android.opengl.EGL14.eglMakeCurrent(d,surface,surface,ctx)) return "";
            String name=android.opengl.GLES20.glGetString(android.opengl.GLES20.GL_RENDERER);
            return name==null ? "" : name;
        } catch (RuntimeException ex) {
            return "";
        } finally {
            android.opengl.EGL14.eglMakeCurrent(d,android.opengl.EGL14.EGL_NO_SURFACE,android.opengl.EGL14.EGL_NO_SURFACE,
                android.opengl.EGL14.EGL_NO_CONTEXT);
            if (surface!=android.opengl.EGL14.EGL_NO_SURFACE) android.opengl.EGL14.eglDestroySurface(d,surface);
            if (ctx!=android.opengl.EGL14.EGL_NO_CONTEXT) android.opengl.EGL14.eglDestroyContext(d,ctx);
            android.opengl.EGL14.eglTerminate(d);
        }
    }

    /** Stores the chip's name for GpuDriverManager and lets it install the app's PanVK. Cheap after the first time. */
    public static void remember(Context context) {
        GpuDriverManager.bundled=MaliGpu::install;
        if (!GpuDriverManager.maliDevice()) return;
        final var prefs=context.getSharedPreferences("gow3",Context.MODE_PRIVATE);
        final String build=Build.FINGERPRINT==null ? "" : Build.FINGERPRINT;
        if (!prefs.getString("gpu_renderer","").isEmpty() && build.equals(prefs.getString("gpu_renderer_build",""))) return;
        final String name=renderer();
        if (!name.isEmpty()) prefs.edit().putString("gpu_renderer",name).putString("gpu_renderer_build",build).apply();
    }

    /** True when the app carries this package (tools/android/bionic/fetch_panvk.sh). */
    public static boolean has(Context context,boolean next) {
        try (InputStream in=context.getAssets().open("drivers/"+(next ? GpuDriverManager.PANVK_NEXT_ZIP : GpuDriverManager.PANVK_ZIP))) {
            return in.read()>=0;
        } catch (IOException e) { return false; }
    }

    /** The app's PanVK 3.2 or 26.3.1, unpacked once into gpu-drivers/<SHA-256> and checked against its pinned sum. */
    static DriverArchive.Installed install(Context context,boolean next) throws Exception {
        final String sha=next ? GpuDriverManager.PANVK_NEXT_SHA256 : GpuDriverManager.PANVK_SHA256;
        final String zip=next ? GpuDriverManager.PANVK_NEXT_ZIP : GpuDriverManager.PANVK_ZIP;
        final File root=new File(context.getFilesDir(),"gpu-drivers");
        try {
            DriverArchive.Installed cached=DriverArchive.read(root,sha,Build.VERSION.SDK_INT);
            DriverArchive.validateLibrary(cached.library);
            return cached;
        } catch (IOException missingOrDamaged) {
            DriverArchive.delete(root,sha);
        }
        try (InputStream in=context.getAssets().open("drivers/"+zip)) {
            DriverArchive.Installed installed=DriverArchive.install(root,in,Build.VERSION.SDK_INT,null,file -> {
                JSONObject json=new JSONObject(new String(Files.readAllBytes(file.toPath()),StandardCharsets.UTF_8));
                if (json.has("schemaVersion") && json.optInt("schemaVersion")!=1) throw new IOException("Unsupported PanVK schema");
                return new DriverArchive.Metadata(json.optString("name",next ? "PanVK 26.3.1 (Mali)" : "PanVK 3.2 (Mali)"),
                    json.getString("libraryName"),Math.max(21,json.optInt("minApi",29)));
            });
            if (!sha.equals(installed.id)) {
                DriverArchive.delete(root,installed.id);
                throw new IOException("PanVK package checksum mismatch");
            }
            return installed;
        }
    }
}

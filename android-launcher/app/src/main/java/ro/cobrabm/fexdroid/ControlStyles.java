package ro.cobrabm.fexdroid;

import android.content.Context;
import android.graphics.Canvas;

/** The looks of the on-screen controls for the launcher's CONTROLS page: the list, which one is chosen, and a picture of each. The
 *  choice is the one that the button and the panel in the game change (TouchControllerOverlay). */
public final class ControlStyles {
    private static final ControlStyle[] ALL=ControlStyle.all();
    private ControlStyles() {}
    public static int count() { return ALL.length; }
    public static String name(int i) { return ALL[i].name; }
    public static int chosen(Context context) {
        String id=context.getSharedPreferences("gow3",Context.MODE_PRIVATE).getString("overlay_style",ALL[0].id);
        for (int i=0;i<ALL.length;i++) if (ALL[i].id.equals(id)) return i;
        return 0;
    }
    public static void choose(Context context,int i) {
        context.getSharedPreferences("gow3",Context.MODE_PRIVATE).edit().putString("overlay_style",ALL[i].id).apply();
    }
    /** Direction pad, stick and the four buttons, in the middle of a card of this size. */
    public static void draw(Canvas c,int i,float width,float height) {
        final float wide=560,high=240,k=Math.min(width/wide,height/high);
        ControlStyle s=ALL[i];
        c.save(); c.translate(width/2,height/2); c.scale(k,k);
        c.save(); c.translate(-165,0); s.pad(c,new boolean[4]); c.restore();
        c.save(); c.translate(5,48); s.stick(c,0,0); c.restore();
        c.save(); c.translate(5,-62); c.scale(0.9f,0.9f); s.shoulder(c,"R1",false,false); c.restore();
        final int[][] at={{0,-70},{70,0},{0,70},{-70,0}}; // triangle, circle, cross, square
        for (int b=0;b<4;b++) { c.save(); c.translate(165+at[b][0],at[b][1]); s.face(c,b,false); c.restore(); }
        c.restore();
    }
}

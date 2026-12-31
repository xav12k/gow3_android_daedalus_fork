package ro.cobrabm.fexdroid;

import android.graphics.Canvas;
import android.graphics.LinearGradient;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.Shader;
import android.graphics.Typeface;
import java.util.HashMap;
import java.util.Map;

/** One look of the on-screen controls: shapes, colours and symbols. Everything is drawn around the origin, in the units of the
 *  1280x720 layout; TouchControllerOverlay moves and scales the canvas. */
final class ControlStyle {
    enum Shape { ROUND, OCTAGON, DIAMOND, TILE }
    enum Pad { BOARD, CROSS, KEYS }
    static final int TRIANGLE=0, CIRCLE=1, CROSS=2, SQUARE=3;
    private static final int WHITE=0xfff2f2f2;

    /** The first one is what a new player gets (WWE 2K19: Red Corner, slanted keys). */
    static ControlStyle[] all() {
        return new ControlStyle[]{
            new ControlStyle("red","Red Corner",Shape.DIAMOND,Pad.KEYS).body(0xf0e3202c,0xf07c0710,0xffff8a8a,2.5f).ink(0xffffffff).accent(0xffff2d3b)
                .press(0xffff8087).slant().title(),
            new ControlStyle("darkred","Dark Red",Shape.ROUND,Pad.BOARD).body(0xdd0c0c0f,0xdd0c0c0f,0xff3a3a42,3).ink(WHITE).accent(0xffff2b2b),
            new ControlStyle("dark","Dark Purple",Shape.ROUND,Pad.BOARD).body(0xdd0c0c0f,0xdd0c0c0f,0xff3a3a42,3).ink(WHITE).accent(0xff9a4dff),
            new ControlStyle("gold","Gold Edition",Shape.ROUND,Pad.CROSS).body(0xfff9d878,0xffb07a1c,0xffffeeb0,2.5f).ink(0xff1c1405).accent(0xffffc233)
                .press(0xfffff3c4).title(),
            new ControlStyle("champion","Championship",Shape.OCTAGON,Pad.BOARD).body(0xf01d1a18,0xf0070606,0xffe2ad3b,5).ink(0xffffd97a).accent(0xffe2ad3b)
                .press(0xff6b4a10).studs().title(),
            new ControlStyle("blue","Blue Corner",Shape.TILE,Pad.KEYS).body(0xf01f6fe8,0xf0072468,0xff9cc8ff,2.5f).ink(0xffffffff).accent(0xff3f97ff)
                .press(0xff8cc0ff).slant().title(),
            new ControlStyle("neon","Arena Neon",Shape.ROUND,Pad.CROSS).body(0xb0060812,0xb0060812,0xff35e0ff,3).accent(0xffff3fd0)
                .inks(0xff3dffb5,0xffff4f6e,0xff4fb4ff,0xffff6fe8,0xff35e0ff).press(0xc0244064).glow(),
            new ControlStyle("classic","Classic Pad",Shape.ROUND,Pad.CROSS).body(0xf0474b57,0xf01a1c22,0xff6c7180,2).accent(0xff8d93a5)
                .inks(0xff4fd6a8,0xfff0616d,0xff7fb0f5,0xffe58ad0,0xffe6e8ee).press(0xff7a8092),
            new ControlStyle("ghost","Ghost",Shape.ROUND,Pad.KEYS).body(0x14ffffff,0x14ffffff,0xb0ffffff,2).ink(0xd0ffffff).accent(0xb0ffffff)
                .press(0x70ffffff),
        };
    }

    final String id,name;
    private final Shape shape; private final Pad pad;
    private int top,bottom,rim,pressed=0xff4a4a54,accent,text;
    private final int[] symbols=new int[4];
    private float rimWidth;
    private boolean studs,slant,glow,title;
    private float strength=1; // 1: as designed, less: more of the game shows through
    private Typeface titleFont=Typeface.DEFAULT_BOLD;
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path path=new Path();
    private final Map<Integer,Shader> gradients=new HashMap<>();

    private ControlStyle(String id,String name,Shape shape,Pad pad) { this.id=id; this.name=name; this.shape=shape; this.pad=pad; }
    private ControlStyle body(int top,int bottom,int rim,float width) { this.top=top; this.bottom=bottom; this.rim=rim; rimWidth=width; return this; }
    private ControlStyle ink(int color) { return inks(color,color,color,color,color); }
    private ControlStyle inks(int triangle,int circle,int cross,int square,int text) {
        symbols[0]=triangle; symbols[1]=circle; symbols[2]=cross; symbols[3]=square; this.text=text; return this;
    }
    private ControlStyle accent(int color) { accent=color; return this; }
    private ControlStyle press(int color) { pressed=color; return this; }
    private ControlStyle studs() { studs=true; return this; }
    private ControlStyle slant() { slant=true; return this; }
    private ControlStyle glow() { glow=true; return this; }
    private ControlStyle title() { title=true; return this; }

    void font(Typeface font) { titleFont=font; }
    void strength(float value) { if (value!=strength) { strength=value; gradients.clear(); } }

    private int faded(int color) { return Math.round((color>>>24)*strength)<<24 | color&0xffffff; }
    private void stroke(int color,float width) {
        paint.setShader(null); paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(width);
        paint.setStrokeCap(Paint.Cap.ROUND); paint.setStrokeJoin(Paint.Join.ROUND); paint.setColor(faded(color));
    }
    private void fill(boolean lit,float half) {
        paint.setStyle(Paint.Style.FILL); paint.setShader(null); paint.setColor(lit ? faded(pressed) : faded(top));
        if (lit || top==bottom) return;
        paint.setColor(0xff000000);
        paint.setShader(gradients.computeIfAbsent(Math.round(half),h -> new LinearGradient(0,-h,0,h,faded(top),faded(bottom),Shader.TileMode.CLAMP)));
    }
    /** The outline in `path`, with light around it for the glowing look. */
    private void outline(Canvas c,int color,float width) {
        if (glow) { stroke(color&0xffffff|0x30000000,width*4); c.drawPath(path,paint); stroke(color&0xffffff|0x50000000,width*2.2f); c.drawPath(path,paint); }
        stroke(color,width); c.drawPath(path,paint);
    }
    private void outlineOf(Shape form,float r) {
        path.reset();
        switch (form) {
            case OCTAGON: for (int i=0;i<8;i++) {
                    double a=Math.PI/8+i*Math.PI/4; float x=(float)Math.cos(a)*r*1.06f,y=(float)Math.sin(a)*r*1.06f;
                    if (i==0) path.moveTo(x,y); else path.lineTo(x,y);
                } path.close(); break;
            case DIAMOND: { // a turnbuckle pad on its corner
                float d=r*1.18f,k=r*0.24f;
                path.moveTo(-k,-d+k); path.quadTo(0,-d,k,-d+k); path.lineTo(d-k,-k); path.quadTo(d,0,d-k,k);
                path.lineTo(k,d-k); path.quadTo(0,d,-k,d-k); path.lineTo(-d+k,k); path.quadTo(-d,0,-d+k,-k); path.close(); break;
            }
            case TILE: path.addRoundRect(-r*0.92f,-r*0.92f,r*0.92f,r*0.92f,r*0.3f,r*0.3f,Path.Direction.CW); break;
            default: path.addCircle(0,0,r,Path.Direction.CW);
        }
    }
    private void body(Canvas c,Shape form,float r,int edge,boolean lit) {
        outlineOf(form,r); fill(lit,r); c.drawPath(path,paint); outline(c,edge,rimWidth);
        if (form==Shape.ROUND && !glow && !id.equals("ghost")) { // gloss on the upper left edge
            stroke(0x33ffffff,3); c.drawArc(-r+6,-r+6,r-6,r-6,200,70,false,paint);
        }
        if (studs) { outlineOf(form,r-8); stroke(accent&0xffffff|0x80000000,1.5f); c.drawPath(path,paint); }
    }

    void face(Canvas c,int symbol,boolean lit) {
        body(c,shape,39,glow ? symbols[symbol] : rim,lit);
        symbol(c,symbol,15);
    }
    private void symbol(Canvas c,int symbol,float s) {
        path.reset();
        switch (symbol) {
            case TRIANGLE: path.moveTo(0,-s); path.lineTo(s*0.95f,s*0.7f); path.lineTo(-s*0.95f,s*0.7f); path.close(); break;
            case CIRCLE: path.addCircle(0,0,s*0.85f,Path.Direction.CW); break;
            case CROSS: path.moveTo(-s*0.8f,-s*0.8f); path.lineTo(s*0.8f,s*0.8f); path.moveTo(s*0.8f,-s*0.8f); path.lineTo(-s*0.8f,s*0.8f); break;
            default: path.addRect(-s*0.78f,-s*0.78f,s*0.78f,s*0.78f,Path.Direction.CW);
        }
        outline(c,symbols[symbol],title ? 4.5f : 3.5f);
    }
    void label(Canvas c,String words,float y,float size) {
        paint.setShader(null); paint.setStyle(Paint.Style.FILL); paint.setColor(faded(text));
        paint.setTypeface(title ? titleFont : Typeface.DEFAULT_BOLD); paint.setTextSize(title ? size*1.1f : size);
        paint.setTextAlign(Paint.Align.CENTER);
        c.drawText(words,0,y-(paint.ascent()+paint.descent())/2,paint);
    }
    void shoulder(Canvas c,String words,boolean trigger,boolean lit) {
        path.reset();
        if (slant) { path.moveTo(-44,-25); path.lineTo(58,-25); path.lineTo(44,25); path.lineTo(-58,25); path.close(); }
        else if (shape==Shape.OCTAGON) {
            path.moveTo(-42,-25); path.lineTo(42,-25); path.lineTo(54,-12); path.lineTo(54,12); path.lineTo(42,25);
            path.lineTo(-42,25); path.lineTo(-54,12); path.lineTo(-54,-12); path.close();
        } else path.addRoundRect(-54,-25,54,25,12,12,Path.Direction.CW);
        fill(lit,25); c.drawPath(path,paint); outline(c,rim,Math.min(rimWidth,3.5f));
        if (trigger) { // three fine ribs, like the grip of a trigger
            stroke(text&0xffffff|0x50000000,1.5f);
            for (int i=0;i<3;i++) c.drawLine(-32,-17+i*5,32,-17+i*5,paint);
        }
        label(c,words,trigger ? 6 : 0,19);
    }
    void small(Canvas c,float r,String words,boolean lit) {
        body(c,shape==Shape.DIAMOND ? Shape.ROUND : shape,r,rim,lit);
        if (words!=null) label(c,words,0,19);
    }
    void share(Canvas c,boolean lit) {
        small(c,32,null,lit); path.reset();
        path.moveTo(-10,-2); path.lineTo(-10,11); path.lineTo(10,11); path.lineTo(10,-2);
        path.moveTo(0,4); path.lineTo(0,-13); path.moveTo(-6,-7); path.lineTo(0,-13); path.lineTo(6,-7);
        stroke(text,3.5f); c.drawPath(path,paint);
    }
    void menu(Canvas c,boolean lit) {
        small(c,32,null,lit); stroke(text,3.5f);
        for (int i=-1;i<=1;i++) c.drawLine(-11,i*8,11,i*8,paint);
    }
    /** A small controller: the button that opens the choice of styles. */
    void swap(Canvas c,boolean lit) {
        small(c,32,null,lit); path.reset();
        path.moveTo(-9,-9); path.lineTo(9,-9); path.cubicTo(15,-9,17,-3,19,7); path.cubicTo(20,14,13,14,8,6); path.lineTo(-8,6);
        path.cubicTo(-13,14,-20,14,-19,7); path.cubicTo(-17,-3,-15,-9,-9,-9); path.close();
        stroke(text,3); c.drawPath(path,paint);
        c.drawLine(-10,-2,-4,-2,paint); c.drawLine(-7,-5,-7,1,paint); c.drawPoint(6,-1,paint); c.drawPoint(10,-4,paint);
    }
    /** lit: up, left, right, down. */
    void pad(Canvas c,boolean[] lit) {
        int[][] at={{0,-70},{-70,0},{70,0},{0,70}};
        if (pad==Pad.BOARD) {
            path.reset();
            if (shape==Shape.OCTAGON) outlineOf(Shape.OCTAGON,106); else path.addRoundRect(-106,-106,106,106,34,34,Path.Direction.CW);
            fill(false,106); c.drawPath(path,paint); outline(c,rim,rimWidth);
            if (studs) { outlineOf(shape,95); stroke(accent&0xffffff|0x80000000,1.5f); c.drawPath(path,paint); }
        } else if (pad==Pad.CROSS) {
            float a=34,b=104,k=14; path.reset();
            path.moveTo(-a+k,-b); path.lineTo(a-k,-b); path.quadTo(a,-b,a,-b+k); path.lineTo(a,-a); path.lineTo(b-k,-a); path.quadTo(b,-a,b,-a+k);
            path.lineTo(b,a-k); path.quadTo(b,a,b-k,a); path.lineTo(a,a); path.lineTo(a,b-k); path.quadTo(a,b,a-k,b);
            path.lineTo(-a+k,b); path.quadTo(-a,b,-a,b-k); path.lineTo(-a,a); path.lineTo(-b+k,a); path.quadTo(-b,a,-b,a-k);
            path.lineTo(-b,-a+k); path.quadTo(-b,-a,-b+k,-a); path.lineTo(-a,-a); path.lineTo(-a,-b+k); path.quadTo(-a,-b,-a+k,-b); path.close();
            fill(false,104); c.drawPath(path,paint); outline(c,rim,rimWidth);
        }
        for (int i=0;i<4;i++) {
            c.save(); c.translate(at[i][0],at[i][1]);
            if (pad==Pad.KEYS) { // four keys that point to the middle
                c.rotate(i==0 ? 0 : i==1 ? 270 : i==2 ? 90 : 180); path.reset();
                path.moveTo(-26,-34); path.lineTo(26,-34); path.quadTo(34,-34,34,-26); path.lineTo(34,6); path.lineTo(0,38); path.lineTo(-34,6);
                path.lineTo(-34,-26); path.quadTo(-34,-34,-26,-34); path.close();
                fill(lit[i],36); c.drawPath(path,paint); outline(c,rim,rimWidth);
                path.reset(); path.moveTo(-12,-4); path.lineTo(0,-16); path.lineTo(12,-4); outline(c,text,5);
            } else {
                if (lit[i]) { paint.setShader(null); paint.setStyle(Paint.Style.FILL); paint.setColor(faded(pressed)); c.drawCircle(0,0,28,paint); }
                c.rotate(i==0 ? 0 : i==1 ? 270 : i==2 ? 90 : 180); path.reset();
                path.moveTo(-14,7); path.lineTo(0,-7); path.lineTo(14,7);
                outline(c,id.startsWith("dark") && !lit[i] ? 0xff8b8b94 : text,5);
            }
            c.restore();
        }
        if (pad!=Pad.KEYS) { paint.setShader(null); paint.setStyle(Paint.Style.FILL); paint.setColor(faded(id.equals("gold") ? text : accent)); c.drawCircle(0,0,6,paint); }
    }
    /** x, y: where the thumb holds the knob. */
    void stick(Canvas c,float x,float y) {
        boolean light=id.equals("gold"),ghost=id.equals("ghost");
        path.reset(); path.addCircle(0,0,57,Path.Direction.CW);
        paint.setShader(null); paint.setStyle(Paint.Style.FILL); paint.setColor(faded(ghost ? top : light ? 0xb0141008 : 0xd00a0a0d)); c.drawPath(path,paint);
        path.reset(); path.addCircle(0,0,52,Path.Direction.CW); outline(c,accent,ghost ? 2 : glow ? 3.5f : 6);
        if (studs || slant) { // four marks, like the corners of the ring
            stroke(rim,3); for (int i=0;i<4;i++) { double a=Math.PI/4+i*Math.PI/2; float u=(float)Math.cos(a),v=(float)Math.sin(a); c.drawLine(u*40,v*40,u*46,v*46,paint); }
        }
        c.save(); c.translate(x,y);
        body(c,studs ? Shape.OCTAGON : Shape.ROUND,32,rim,false);
        if (title) { stroke(text&0xffffff|0x90000000,2.5f); c.drawCircle(0,0,13,paint); }
        c.restore();
    }
    /** The four buttons side by side over a line in the colour of the sticks, for the list of styles, 100 wide. */
    void preview(Canvas c) {
        for (int i=0;i<4;i++) { c.save(); c.translate((i-1.5f)*24.5f,-3); c.scale(0.27f,0.27f); face(c,i,false); c.restore(); }
        stroke(accent,3); c.drawLine(-20,17,20,17,paint);
    }
}

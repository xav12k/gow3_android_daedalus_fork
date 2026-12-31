package ro.cobrabm.fexdroid;

import android.content.Context;
import android.content.SharedPreferences;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.PointF;
import android.graphics.Typeface;
import android.util.SparseArray;
import android.view.MotionEvent;
import android.view.View;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;

/** The on-screen controller: a look to choose (ControlStyle), and a layout whose buttons can be moved and resized. */
final class TouchControllerOverlay extends View {
    private static final String STYLE="style"; // not a button of the game: it opens the choice of looks
    private static final String[] NAMES={
        "l2","l1","touchpad","options","r1","r2","dpad",
        "triangle","circle","cross","square",
        "leftstick","l3","r3","rightstick",STYLE
    };
    private static final float[][] DEFAULT={
        {87,105},{213,105},{640,105},{773,105},{1067,105},{1193,105},{160,465},
        {1120,405},{1190,475},{1120,545},{1050,475},
        {320,612},{420,614},{860,614},{960,612},{507,105}
    };
    private static final String[] ARROWS={"up","left","right","down"};
    private static final int GOLD=0xffff2b2b, NIGHT=0xf20b1020, SOFT=0xffcdb8ba;
    // Percent: of all buttons together, of one button, and how much of the design shows.
    private static final int SIZE_LEAST=70, SIZE_MOST=115, OWN_LEAST=60, OWN_MOST=160, STRENGTH_LEAST=30;
    private enum Mode { PLAY, EDIT, STYLE }
    private final PadBridge pad;
    private final SharedPreferences preferences;
    private final Paint paint=new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Map<String,PointF> centers=new LinkedHashMap<>();
    private final Map<String,Integer> sizes=new LinkedHashMap<>();
    private final SparseArray<String> controls=new SparseArray<>();
    private final SparseArray<PointF> positions=new SparseArray<>();
    private final Set<String> pressed=new LinkedHashSet<>();
    private final ControlStyle[] styles=ControlStyle.all();
    private ControlStyle style=styles[0];
    private int size=100,strength=100;
    private boolean mouseDown;
    private Mode mode=Mode.PLAY;
    private final boolean mouseEnabled;
    private int editPointer=-1;
    private String dragged,chosen;
    private final Set<String> hidden=new LinkedHashSet<>(); // buttons the player does not want to see
    private boolean floating,grid;  // the left stick starts where the thumb lands; buttons snap to a grid while they are moved
    private boolean away;           // a controller is used: nothing on the screen until it is touched
    private final PointF landed=new PointF(); // the middle of the floating stick while it is held
    private float drawnX,drawnY;    // the thumbs as they were last drawn
    private static final int GRID=20;
    private String note; // what SAVE or LOAD did, in the style panel
    private Typeface titleFont=Typeface.DEFAULT_BOLD;

    TouchControllerOverlay(Context context,PadBridge pad,boolean mouseEnabled) {
        super(context); this.pad=pad; this.mouseEnabled=mouseEnabled;
        preferences=context.getSharedPreferences("gow3",Context.MODE_PRIVATE);
        try { titleFont=getResources().getFont(com.gow3.android.R.font.anton); } catch (RuntimeException ignored) { /* the bold one of the phone */ }
        for (ControlStyle s:styles) s.font(titleFont);
        for (String name:NAMES) { centers.put(name,new PointF()); sizes.put(name,100); }
        read("overlay_");
        setContentDescription("On-screen PlayStation controller");
    }

    /** The whole setup under the names of `prefix`: "overlay_" is the one in use, "overlay_saved_" the player's own. */
    private void read(String prefix) {
        for (int i=0;i<NAMES.length;i++) {
            String name=NAMES[i]; float x=DEFAULT[i][0],y=DEFAULT[i][1];
            if (name.equals("dpad") && !preferences.contains(prefix+"x_dpad")) { // layouts of older versions: four arrows on their own
                x=0; y=0;
                float[][] old={{160,395},{90,465},{230,465},{160,535}};
                for (int a=0;a<4;a++) {
                    x+=preferences.getFloat(prefix+"x_"+ARROWS[a],old[a][0])/4; y+=preferences.getFloat(prefix+"y_"+ARROWS[a],old[a][1])/4;
                }
            }
            centers.get(name).set(preferences.getFloat(prefix+"x_"+name,x),preferences.getFloat(prefix+"y_"+name,y));
            sizes.put(name,within(preferences.getInt(prefix+"size_"+name,100),OWN_LEAST,OWN_MOST));
            if (preferences.getBoolean(prefix+"hidden_"+name,false)) hidden.add(name); else hidden.remove(name);
        }
        floating=preferences.getBoolean("stick_floating",false);
        grid=preferences.getBoolean("overlay_grid",false);
        size=within(preferences.getInt(prefix+"size",100),SIZE_LEAST,SIZE_MOST);
        strength=within(preferences.getInt(prefix+"strength",100),STRENGTH_LEAST,100);
        String id=preferences.getString(prefix+"style",styles[0].id);
        style=styles[0];
        for (ControlStyle s:styles) { s.strength(strength/100f); if (s.id.equals(id)) style=s; }
    }
    private void write(String prefix) {
        SharedPreferences.Editor editor=preferences.edit();
        for (String name:NAMES) {
            PointF p=centers.get(name);
            editor.putFloat(prefix+"x_"+name,p.x).putFloat(prefix+"y_"+name,p.y).putInt(prefix+"size_"+name,sizes.get(name))
                .putBoolean(prefix+"hidden_"+name,hidden.contains(name));
        }
        editor.putInt(prefix+"size",size).putInt(prefix+"strength",strength).putString(prefix+"style",style.id).apply();
    }
    private static int within(int value,int least,int most) { return Math.max(least,Math.min(most,value)); }

    String styleName() { return style.name; }
    boolean floatingStick() { return floating; }
    void setFloatingStick(boolean on) { release(); floating=on; preferences.edit().putBoolean("stick_floating",on).apply(); }
    /** Input of a controller: the controls on the screen are in the way now. */
    void controllerUsed() { if (!away && mode==Mode.PLAY) { away=true; release(); } }
    private PointF center(String name) { return centers.get(name); }
    /** Where a stick rests: the floating one under the thumb that holds it. */
    private PointF home(String name) {
        if (floating && name.equals("leftstick")) for (int i=0;i<controls.size();i++) if (name.equals(controls.valueAt(i))) return landed;
        return center(name);
    }
    /** How large a button is drawn and felt, 1: as designed. */
    private float factor(String name) { return size/100f*sizes.get(name)/100f; }
    // The 1280x720 layout drawn at one scale in the centred 16:9 area, as the game (MainActivity):
    // round on any screen shape. Controls may be dragged into the bars around it.
    private float scale() { return Math.max(1e-3f,Math.min(getWidth()/1280f,getHeight()/720f)); }
    private float offsetX() { return (getWidth()-1280f*scale())/2f; }
    private float offsetY() { return (getHeight()-720f*scale())/2f; }
    private float layoutX(MotionEvent e,int index) { return (e.getX(index)-offsetX())/scale(); }
    private float layoutY(MotionEvent e,int index) { return (e.getY(index)-offsetY())/scale(); }
    private static float distance(float x,float y,PointF p) { return (float)Math.hypot(x-p.x,y-p.y); }
    private static boolean stick(String name) { return name.equals("leftstick") || name.equals("rightstick"); }
    private static boolean rectangle(String name) {
        return name.equals("l1") || name.equals("l2") || name.equals("r1") || name.equals("r2");
    }
    private String hit(float x,float y) {
        String winner=null; float best=Float.MAX_VALUE;
        for (String name:NAMES) {
            if (mode==Mode.PLAY && hidden.contains(name)) continue;
            PointF p=center(name); float k=factor(name);
            float dx=Math.abs(x-p.x)/k,dy=Math.abs(y-p.y)/k,far=distance(x,y,p)/k;
            boolean inside=rectangle(name) ? dx<62 && dy<38
                    : far<(name.equals("dpad") ? 112 : stick(name) ? 70 : name.equals("l3") || name.equals("r3") ? 39
                                       : name.equals("touchpad") || name.equals("options") || name.equals(STYLE) ? 40 : 48);
            // The large ones give way to a small one that lies on them.
            float rank=name.equals("dpad") ? far+1000 : far;
            if (inside && rank<best) { best=rank; winner=name; }
        }
        // The floating stick: anywhere on the left where no button is, below the upper ones.
        if (winner==null && floating && mode==Mode.PLAY && x<520 && y>190 && !hidden.contains("leftstick")) winner="leftstick";
        return winner;
    }
    private static int axis(float v) { return Math.max(0,Math.min(255,Math.round((v+1f)*127.5f))); }

    private void publish() {
        pressed.clear();
        int lx=128,ly=128,rx=128,ry=128,l2=0,r2=0;
        boolean left=false,right=false,mouse=false; choosing=false;
        for (int i=0;i<controls.size();i++) {
            String control=controls.valueAt(i);
            PointF p=positions.get(controls.keyAt(i));
            if (p==null) continue;
            if (control.equals(STYLE)) { choosing=true; continue; }
            if (control.equals("dpad")) {
                PointF c=center(control); float dead=22*factor(control);
                if (p.x<c.x-dead) pressed.add("left");
                if (p.x>c.x+dead) pressed.add("right");
                if (p.y<c.y-dead) pressed.add("up");
                if (p.y>c.y+dead) pressed.add("down");
            } else if (control.equals("leftstick")) {
                left=true; PointF c=home(control); float reach=56*factor(control);
                lx=axis(Math.max(-1f,Math.min(1f,(p.x-c.x)/reach)));
                ly=axis(Math.max(-1f,Math.min(1f,(p.y-c.y)/reach)));
            } else if (control.equals("rightstick")) {
                right=true; PointF c=center(control); float reach=56*factor(control);
                rx=axis(Math.max(-1f,Math.min(1f,(p.x-c.x)/reach)));
                ry=axis(Math.max(-1f,Math.min(1f,(p.y-c.y)/reach)));
            } else if (control.equals("l2")) { l2=255; pressed.add(control); }
            else if (control.equals("r2")) { r2=255; pressed.add(control); }
            else if (control.equals("touchpad")) pressed.add("touchpad_right"); /* 右侧点击:打开游戏暂停菜单,进而可进存档列表 */
            else if (control.equals("mouse")) {
                if (!mouse) XInput.moveTo(Math.max(0,Math.min(1279,Math.round(p.x))),
                                          Math.max(0,Math.min(719,Math.round(p.y))));
                mouse=true;
            } else pressed.add(control);
        }
        if (mouse!=mouseDown) { XInput.button(1,mouse); mouseDown=mouse; }
        pad.virtual(pressed,lx,ly,rx,ry,left,right,l2,r2);
        // A picture of all controls costs the phone time that the game needs: only when something looks different.
        float x=(left ? lx : 128)+1000*(right ? rx : 128), y=(left ? ly : 128)+1000*(right ? ry : 128);
        String shown=String.join(" ",pressed)+left+right+choosing;
        if (x!=drawnX || y!=drawnY || !shown.equals(drawn)) { drawnX=x; drawnY=y; drawn=shown; invalidate(); }
    }
    private String drawn="";
    private boolean choosing; // a finger is on the button for the looks
    void release() { controls.clear(); positions.clear(); publish(); invalidate(); }
    /** Buttons can be moved and resized until DONE. */
    void edit() { away=false; release(); mode=Mode.EDIT; chosen=null; invalidate(); }
    /** The panel with the looks; the controls around it change at once. */
    void chooseStyle() { away=false; release(); mode=Mode.STYLE; note=null; invalidate(); }
    /** Whether the player is changing the controls, not playing. */
    boolean changing() { return mode!=Mode.PLAY; }
    void done() { if (mode!=Mode.PLAY) write("overlay_"); editPointer=-1; dragged=null; chosen=null; mode=Mode.PLAY; release(); }
    /** Places and sizes as they were; the look stays. */
    void resetLayout() {
        for (int i=0;i<NAMES.length;i++) { centers.get(NAMES[i]).set(DEFAULT[i][0],DEFAULT[i][1]); sizes.put(NAMES[i],100); }
        hidden.clear(); size=100; write("overlay_"); release();
    }

    private void editTouch(MotionEvent e,int action,int at,int id) {
        if (action==MotionEvent.ACTION_CANCEL) { editPointer=-1; dragged=null; }
        else if (action==MotionEvent.ACTION_DOWN) {
            float x=layoutX(e,at),y=layoutY(e,at);
            if (y<72 && x>BAR && x<1280-BAR) { // the bar: smaller, size, larger, hide, grid, done
                if (x>788) { UiSound.tap(getContext()); done(); return; }
                if (x>668) { grid=!grid; preferences.edit().putBoolean("overlay_grid",grid).apply(); UiSound.tap(getContext()); }
                if (x>546 && x<664 && chosen!=null) {
                    if (!hidden.remove(chosen)) hidden.add(chosen);
                    write("overlay_"); UiSound.tap(getContext());
                }
                int step=x<408 ? -10 : x>478 && x<542 ? 10 : 0;
                if (step!=0 && chosen!=null) { sizes.put(chosen,within(sizes.get(chosen)+step,OWN_LEAST,OWN_MOST)); write("overlay_"); UiSound.tap(getContext()); }
                invalidate(); return;
            }
            dragged=chosen=hit(x,y); editPointer=dragged==null ? -1 : id;
            if (dragged!=null) grip.set(center(dragged).x-x,center(dragged).y-y);
        } else if (action==MotionEvent.ACTION_MOVE && editPointer>=0 && dragged!=null) {
            int index=e.findPointerIndex(editPointer);
            float barX=offsetX()/scale(),barY=offsetY()/scale();
            if (index>=0) center(dragged).set(
                Math.max(36-barX,Math.min(1244+barX,snap(layoutX(e,index)+grip.x,640))),
                Math.max(36-barY,Math.min(684+barY,snap(layoutY(e,index)+grip.y,360))));
        } else if ((action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_POINTER_UP) && id==editPointer) {
            editPointer=-1; dragged=null; write("overlay_");
        }
        invalidate();
    }
    /** To the lines of the grid, which start in the middle: what is on the left can mirror what is on the right. */
    private float snap(float v,float middle) { return grid ? middle+Math.round((v-middle)/GRID)*GRID : v; }
    private static final float BAR=340;
    private final PointF grip=new PointF(); // from the finger to the middle of the button it moves

    // The style panel stands in the middle, where no control is: 5 looks in a row, size and strength, the player's own setup.
    private static final float LEFT=325, TOP=148, RIGHT=955, BOTTOM=548, CARD_W=112, KEY_W=143, CARD_H=88, CARDS_Y=200, ROW_Y=422, FOOT_Y=492;
    private static final int IN_ROW=5;
    /** A last row that is not full stands in the middle. */
    private float cardX(int i) {
        int row=Math.min(IN_ROW,styles.length-i/IN_ROW*IN_ROW);
        return (LEFT+RIGHT-row*CARD_W-(row-1)*6)/2+i%IN_ROW*(CARD_W+6);
    }
    private static float cardY(int i) { return CARDS_Y+i/IN_ROW*(CARD_H+10); }
    private static float footX(int i) { return LEFT+18+i*(KEY_W+7.3f); }
    private static final String[] FOOT={"SAVE","LOAD","RESET","DONE"};

    private void styleTouch(float x,float y) {
        String before=style.id+size+strength; note=null;
        for (int i=0;i<styles.length;i++) if (x>=cardX(i) && x<cardX(i)+CARD_W && y>=cardY(i) && y<cardY(i)+CARD_H) style=styles[i];
        if (y>=ROW_Y && y<ROW_Y+44) {
            if (x>=LEFT+85 && x<LEFT+145) size=within(size-5,SIZE_LEAST,SIZE_MOST);
            else if (x>=LEFT+230 && x<LEFT+290) size=within(size+5,SIZE_LEAST,SIZE_MOST);
            else if (x>=LEFT+408 && x<LEFT+468) strength=within(strength-10,STRENGTH_LEAST,100);
            else if (x>=LEFT+552 && x<LEFT+612) strength=within(strength+10,STRENGTH_LEAST,100);
            for (ControlStyle s:styles) s.strength(strength/100f);
        }
        boolean button=false;
        for (int i=0;i<FOOT.length;i++) if (y>=FOOT_Y && y<FOOT_Y+44 && x>=footX(i) && x<footX(i)+KEY_W) {
            button=true;
            if (i==0) { write("overlay_saved_"); note="Your setup is saved"; }
            else if (i==1) {
                if (preferences.contains("overlay_saved_style")) { read("overlay_saved_"); note="Your setup is back"; } else note="Nothing saved yet";
            } else if (i==2) { style=styles[0]; strength=100; for (ControlStyle s:styles) s.strength(1); resetLayout(); note="Style, sizes and places are back to normal"; }
        }
        boolean finished=button && y>=FOOT_Y && x>=footX(3);
        if (button || !before.equals(style.id+size+strength)) { UiSound.tap(getContext()); write("overlay_"); }
        if (finished) done(); else invalidate();
    }

    @Override public boolean onTouchEvent(MotionEvent e) {
        int action=e.getActionMasked(),at=e.getActionIndex(),id=e.getPointerId(at);
        if (mode==Mode.EDIT) { editTouch(e,action,at,id); return true; }
        if (mode==Mode.STYLE) { if (action==MotionEvent.ACTION_DOWN) styleTouch(layoutX(e,at),layoutY(e,at)); return true; }
        if (away) { if (action==MotionEvent.ACTION_DOWN) { away=false; invalidate(); } return true; } // this touch only brings them back
        if (action==MotionEvent.ACTION_CANCEL) { release(); return true; }
        if (action==MotionEvent.ACTION_DOWN || action==MotionEvent.ACTION_POINTER_DOWN) {
            float x=layoutX(e,at),y=layoutY(e,at);
            String name=hit(x,y);
            if (name==null && !mouseEnabled) return true;
            if ("leftstick".equals(name)) landed.set(x,y);
            controls.put(id,name==null ? "mouse" : name);
            positions.put(id,new PointF(x,y));
        } else if (action==MotionEvent.ACTION_UP || action==MotionEvent.ACTION_POINTER_UP) {
            // The looks: only for a tap of one finger alone that ends on the button, not in the middle of a fight.
            boolean open=STYLE.equals(controls.get(id)) && controls.size()==1 && STYLE.equals(hit(layoutX(e,at),layoutY(e,at)));
            controls.remove(id); positions.remove(id);
            if (open) { UiSound.tap(getContext()); chooseStyle(); return true; }
        }
        if (action==MotionEvent.ACTION_MOVE) {
            for (int i=0;i<e.getPointerCount();i++) {
                PointF p=positions.get(e.getPointerId(i));
                if (p!=null) p.set(layoutX(e,i),layoutY(e,i));
            }
        }
        publish(); return true;
    }

    private boolean lit(String name) {
        return name.equals(dragged) || pressed.contains(name) || (choosing && name.equals(STYLE)) || (name.equals("touchpad") && pressed.contains("touchpad_right"));
    }
    private void control(Canvas c,String name) {
        PointF p=home(name); boolean lit=lit(name);
        c.save(); c.translate(p.x,p.y); c.scale(factor(name),factor(name));
        switch (name) {
            case "l1": case "r1": case "l2": case "r2": style.shoulder(c,name.toUpperCase(java.util.Locale.ROOT),name.endsWith("2"),lit); break;
            case "touchpad": style.share(c,lit); break;
            case "options": style.menu(c,lit); break;
            case STYLE: style.swap(c,lit); break;
            case "triangle": style.face(c,ControlStyle.TRIANGLE,lit); break;
            case "circle": style.face(c,ControlStyle.CIRCLE,lit); break;
            case "cross": style.face(c,ControlStyle.CROSS,lit); break;
            case "square": style.face(c,ControlStyle.SQUARE,lit); break;
            case "dpad": {
                boolean[] arrows=new boolean[4];
                for (int i=0;i<4;i++) arrows[i]=pressed.contains(ARROWS[i]);
                style.pad(c,arrows); break;
            }
            case "l3": case "r3": style.small(c,29,name.toUpperCase(java.util.Locale.ROOT),lit); break;
            default: {
                float x=0,y=0;
                for (int i=0;i<controls.size();i++) if (name.equals(controls.valueAt(i))) {
                    PointF held=positions.get(controls.keyAt(i));
                    if (held!=null) {
                        x=Math.max(-27,Math.min(27,(held.x-p.x)/factor(name))); y=Math.max(-27,Math.min(27,(held.y-p.y)/factor(name)));
                    }
                    break;
                }
                style.stick(c,x,y);
            }
        }
        c.restore();
    }

    private void box(Canvas c,float left,float top,float right,float bottom,float round,int fill,int edge,float width) {
        paint.setStyle(Paint.Style.FILL); paint.setColor(fill); c.drawRoundRect(left,top,right,bottom,round,round,paint);
        paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(width); paint.setColor(edge); c.drawRoundRect(left,top,right,bottom,round,round,paint);
    }
    private void words(Canvas c,String text,float x,float y,float size,int color,Paint.Align align,boolean title) {
        paint.setStyle(Paint.Style.FILL); paint.setColor(color); paint.setTypeface(title ? titleFont : Typeface.DEFAULT_BOLD);
        paint.setTextSize(size); paint.setTextAlign(align);
        c.drawText(text,x,y-(paint.ascent()+paint.descent())/2,paint);
    }
    private String say(String text) { return UiText.get(getContext(),text); }
    private void key(Canvas c,float x,float y,float width,String text,boolean strong) {
        box(c,x,y,x+width,y+44,10,strong ? GOLD : 0xff1b2444,strong ? GOLD : 0x66ff2b2b,1.5f);
        words(c,text,x+width/2,y+22,text.length()==1 ? 32 : 19,strong ? 0xff0b1020 : 0xffffffff,Paint.Align.CENTER,true);
    }
    private void drawEditBar(Canvas c) {
        if (grid) {
            paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(1);
            float left=-offsetX()/scale(),top=-offsetY()/scale();
            for (int i=-60;i<=60;i++) {
                paint.setColor(i==0 ? 0x90ff2b2b : 0x28ffffff);
                float x=640+i*GRID,y=360+i*GRID;
                if (x>left && x<1280-left) c.drawLine(x,top,x,720-top,paint);
                if (y>top && y<720-top) c.drawLine(left,y,1280-left,y,paint);
            }
        }
        if (chosen!=null) { // a gold frame around the button that the bar changes
            PointF p=center(chosen); float k=factor(chosen);
            float w=k*(rectangle(chosen) ? 66 : chosen.equals("dpad") ? 116 : stick(chosen) ? 66 : chosen.length()==2 ? 38 : chosen.equals("touchpad") || chosen.equals("options") || chosen.equals(STYLE) ? 41 : 50);
            float h=rectangle(chosen) ? k*34 : w;
            paint.setStyle(Paint.Style.STROKE); paint.setStrokeWidth(3); paint.setColor(GOLD);
            c.drawRoundRect(p.x-w,p.y-h,p.x+w,p.y+h,14,14,paint);
        }
        box(c,BAR,6,1280-BAR,66,14,NIGHT,GOLD,2);
        if (chosen==null) words(c,say("Tap or drag a button"),BAR+162,36,18,0xffffffff,Paint.Align.CENTER,false);
        else {
            key(c,350,14,56,"\u2212",false); key(c,482,14,56,"+",false);
            words(c,sizes.get(chosen)+" %",444,36,20,0xffffffff,Paint.Align.CENTER,true);
            key(c,550,14,110,say(hidden.contains(chosen) ? "SHOW" : "HIDE"),false);
        }
        key(c,672,14,110,say("GRID"),grid);
        key(c,794,14,136,say("DONE"),true);
    }
    private void stepper(Canvas c,float x,String name,int value,float plus) {
        words(c,name,LEFT+x,ROW_Y+22,15,SOFT,Paint.Align.LEFT,true);
        key(c,LEFT+plus-145,ROW_Y,56,"\u2212",false); key(c,LEFT+plus,ROW_Y,56,"+",false);
        words(c,value+" %",LEFT+plus-44.5f,ROW_Y+22,21,0xffffffff,Paint.Align.CENTER,true);
    }
    private void drawStylePanel(Canvas c) {
        box(c,LEFT,TOP,RIGHT,BOTTOM,20,NIGHT,0x99ff2b2b,2);
        words(c,say("CONTROL STYLE"),LEFT+20,TOP+27,25,0xffffffff,Paint.Align.LEFT,true);
        words(c,note!=null ? say(note) : say(style.name),RIGHT-20,TOP+27,17,GOLD,Paint.Align.RIGHT,note==null);
        for (int i=0;i<styles.length;i++) {
            float x=cardX(i),y=cardY(i); boolean on=styles[i]==style;
            box(c,x,y,x+CARD_W,y+CARD_H,12,on ? 0xff2a2f4d : 0xff141b36,on ? GOLD : 0x33ffffff,on ? 3 : 1.5f);
            c.save(); c.translate(x+CARD_W/2,y+35); styles[i].preview(c); c.restore();
            words(c,say(styles[i].name),x+CARD_W/2,y+71,13,on ? GOLD : 0xffffffff,Paint.Align.CENTER,false);
        }
        stepper(c,20,say("SIZE"),size,232); stepper(c,316,say("VISIBILITY"),strength,554);
        for (int i=0;i<FOOT.length;i++) key(c,footX(i),FOOT_Y,KEY_W,say(FOOT[i]),i==3);
    }
    @Override protected void onDraw(Canvas c) {
        super.onDraw(c); c.save(); c.translate(offsetX(),offsetY()); c.scale(scale(),scale());
        if (away && mode==Mode.PLAY) { c.restore(); return; }
        for (String name:NAMES) {
            if (!hidden.contains(name)) control(c,name);
            else if (mode==Mode.EDIT) { // to be found again
                PointF p=center(name); int layer=c.saveLayerAlpha(p.x-180,p.y-180,p.x+180,p.y+180,70);
                control(c,name); c.restoreToCount(layer);
            }
        }
        if (mode==Mode.EDIT) drawEditBar(c);
        else if (mode==Mode.STYLE) drawStylePanel(c);
        c.restore();
    }
}

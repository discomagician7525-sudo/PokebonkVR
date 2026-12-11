package local.pokebonkvr;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Color;
import android.graphics.Paint;
import android.graphics.RectF;
import android.graphics.Typeface;
import android.view.KeyEvent;
import java.nio.ByteBuffer;
import java.util.ArrayList;

/**
 * The two little pictures drawn on the Java side and shown in VR: the keyboard (a letters page and a symbols page) and the
 * wrist panel. The native side only uploads them as textures; this class also finds which key is under the pointer.
 */
final class Panels {
    static final int KB_W = 1000, KB_H = 360;
    static final int WR_W = 600, WR_H = 400;
    static final int SET_W = 720, SET_H = 920;

    /** Settings rows, top to bottom; each has a label, a value and a left and right arrow. */
    static final String[] SETTING_LABELS = {"Resolution", "Game sharpness", "Interface size", "Theme", "Volume", "Glow", "Room", "Room light"};
    static final int SET_ROW_TOP = 90, SET_ROW_H = 88;
    static final int SET_RELOAD = 100, SET_CLOSE = 101;

    static final int NORMAL = 0, SHIFT = 1, CLOSE = 2, SYMBOLS = 3, LETTERS = 4;

    static final class Key {
        final String label;
        final int code;
        final int kind;
        final boolean forceShift;  // the character needs Shift held (for example "!" is Shift + 1)
        final RectF box;

        Key(String label, int code, int kind, boolean forceShift, RectF box) {
            this.label = label;
            this.code = code;
            this.kind = kind;
            this.forceShift = forceShift;
            this.box = box;
        }
    }

    private final Key[] letters, symbols;
    /** The keys of the page being shown (indexes returned by keyAt refer to this array). */
    Key[] keys;
    private final Bitmap kbBitmap = Bitmap.createBitmap(KB_W, KB_H, Bitmap.Config.ARGB_8888);
    private final Bitmap wrBitmap = Bitmap.createBitmap(WR_W, WR_H, Bitmap.Config.ARGB_8888);
    final ByteBuffer kbBytes = ByteBuffer.allocateDirect(KB_W * KB_H * 4);
    final ByteBuffer wrBytes = ByteBuffer.allocateDirect(WR_W * WR_H * 4);
    private final Bitmap setBitmap = Bitmap.createBitmap(SET_W, SET_H, Bitmap.Config.ARGB_8888);
    final ByteBuffer setBytes = ByteBuffer.allocateDirect(SET_W * SET_H * 4);
    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint edge = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);

    Panels() {
        edge.setStyle(Paint.Style.STROKE);
        edge.setStrokeWidth(3);
        text.setTypeface(Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD));
        text.setTextAlign(Paint.Align.CENTER);
        text.setColor(Color.WHITE);

        // each page is five rows of 13 equal columns; a key is: label, Android key code, kind, width in columns, needs Shift
        letters = layout(new Object[][][] {
            {d(1), d(2), d(3), d(4), d(5), d(6), d(7), d(8), d(9), d(0), u("-", KeyEvent.KEYCODE_MINUS),
                {"Bksp", KeyEvent.KEYCODE_DEL, NORMAL, 2}},
            {l('q'), l('w'), l('e'), l('r'), l('t'), l('y'), l('u'), l('i'), l('o'), l('p'),
                u(",", KeyEvent.KEYCODE_COMMA), u(".", KeyEvent.KEYCODE_PERIOD), u("@", KeyEvent.KEYCODE_AT)},
            {l('a'), l('s'), l('d'), l('f'), l('g'), l('h'), l('j'), l('k'), l('l'),
                {"Enter", KeyEvent.KEYCODE_ENTER, NORMAL, 4}},
            {{"Shift", -1, SHIFT, 2}, l('z'), l('x'), l('c'), l('v'), l('b'), l('n'), l('m'),
                u("/", KeyEvent.KEYCODE_SLASH), {"Esc", KeyEvent.KEYCODE_ESCAPE, NORMAL, 3}},
            {{"Close", -1, CLOSE, 3}, {"Sym", -1, SYMBOLS, 2}, {"Space", KeyEvent.KEYCODE_SPACE, NORMAL, 6},
                {"Tab", KeyEvent.KEYCODE_TAB, NORMAL, 2}},
        });
        symbols = layout(new Object[][][] {
            {s("!", KeyEvent.KEYCODE_1), s("@", KeyEvent.KEYCODE_2), s("#", KeyEvent.KEYCODE_3), s("$", KeyEvent.KEYCODE_4),
                s("%", KeyEvent.KEYCODE_5), s("^", KeyEvent.KEYCODE_6), s("&", KeyEvent.KEYCODE_7), s("*", KeyEvent.KEYCODE_8),
                s("(", KeyEvent.KEYCODE_9), s(")", KeyEvent.KEYCODE_0), s("_", KeyEvent.KEYCODE_MINUS),
                {"Bksp", KeyEvent.KEYCODE_DEL, NORMAL, 2}},
            {u("-", KeyEvent.KEYCODE_MINUS), u("=", KeyEvent.KEYCODE_EQUALS), s("+", KeyEvent.KEYCODE_EQUALS),
                u("[", KeyEvent.KEYCODE_LEFT_BRACKET), u("]", KeyEvent.KEYCODE_RIGHT_BRACKET),
                s("{", KeyEvent.KEYCODE_LEFT_BRACKET), s("}", KeyEvent.KEYCODE_RIGHT_BRACKET),
                u("\\", KeyEvent.KEYCODE_BACKSLASH), s("|", KeyEvent.KEYCODE_BACKSLASH), u(";", KeyEvent.KEYCODE_SEMICOLON),
                s(":", KeyEvent.KEYCODE_SEMICOLON), s("\"", KeyEvent.KEYCODE_APOSTROPHE), u("'", KeyEvent.KEYCODE_APOSTROPHE)},
            {s("<", KeyEvent.KEYCODE_COMMA), s(">", KeyEvent.KEYCODE_PERIOD), s("?", KeyEvent.KEYCODE_SLASH),
                u("/", KeyEvent.KEYCODE_SLASH), u(",", KeyEvent.KEYCODE_COMMA), u(".", KeyEvent.KEYCODE_PERIOD),
                s("~", KeyEvent.KEYCODE_GRAVE), u("`", KeyEvent.KEYCODE_GRAVE),
                {"Enter", KeyEvent.KEYCODE_ENTER, NORMAL, 5}},
            {{"ABC", -1, LETTERS, 3}, {"Esc", KeyEvent.KEYCODE_ESCAPE, NORMAL, 3}, {"Tab", KeyEvent.KEYCODE_TAB, NORMAL, 3},
                {"Close", -1, CLOSE, 4}},
            {{"Space", KeyEvent.KEYCODE_SPACE, NORMAL, 13}},
        });
        keys = letters;
    }

    private static Key[] layout(Object[][][] rows) {
        ArrayList<Key> list = new ArrayList<>();
        float unit = KB_W / 13f, rowH = KB_H / 5f, gap = 4;
        for (int r = 0; r < rows.length; r++) {
            float x = 0;
            for (Object[] k : rows[r]) {
                int span = (Integer) k[3];
                boolean forceShift = k.length > 4 && (Boolean) k[4];
                float w = span * unit;
                list.add(new Key((String) k[0], (Integer) k[1], (Integer) k[2], forceShift,
                        new RectF(x + gap, r * rowH + gap, x + w - gap, (r + 1) * rowH - gap)));
                x += w;
            }
        }
        return list.toArray(new Key[0]);
    }

    private static Object[] d(int n) {
        return new Object[] {Integer.toString(n), KeyEvent.KEYCODE_0 + n, NORMAL, 1};
    }

    private static Object[] l(char c) {
        return new Object[] {String.valueOf(c), KeyEvent.KEYCODE_A + (c - 'a'), NORMAL, 1};
    }

    /** A key typed as it is. */
    private static Object[] u(String label, int code) {
        return new Object[] {label, code, NORMAL, 1, Boolean.FALSE};
    }

    /** A key typed with Shift held. */
    private static Object[] s(String label, int code) {
        return new Object[] {label, code, NORMAL, 1, Boolean.TRUE};
    }

    boolean onSymbols() {
        return keys == symbols;
    }

    void setPage(boolean symbolPage) {
        keys = symbolPage ? symbols : letters;
    }

    /** Index of the key at a position on the picture (u, v from 0 to 1, v from the top), or -1. */
    int keyAt(float u, float v) {
        float x = u * KB_W, y = v * KB_H;
        for (int i = 0; i < keys.length; i++) {
            if (keys[i].box.contains(x, y)) {
                return i;
            }
        }
        return -1;
    }

    ByteBuffer drawKeyboard(int hover, boolean shift) {
        Canvas c = new Canvas(kbBitmap);
        c.drawColor(Color.rgb(24, 22, 40));
        boolean symbolPage = onSymbols();
        for (int i = 0; i < keys.length; i++) {
            Key k = keys[i];
            boolean special = k.label.length() > 1;
            int base = k.kind == CLOSE ? Color.rgb(140, 50, 50)
                    : k.kind == SHIFT && shift ? Color.rgb(60, 120, 200)
                    : k.kind == SYMBOLS || k.kind == LETTERS ? Color.rgb(70, 100, 150)
                    : special ? Color.rgb(78, 66, 110) : Color.rgb(54, 48, 84);
            fill.setColor(i == hover ? Color.rgb(250, 200, 60) : base);
            c.drawRoundRect(k.box, 10, 10, fill);
            edge.setColor(Color.rgb(160, 150, 220));
            c.drawRoundRect(k.box, 10, 10, edge);
            text.setColor(i == hover ? Color.BLACK : Color.WHITE);
            text.setTextSize(special ? 34 : 48);
            String label = !special && shift && !symbolPage ? k.label.toUpperCase() : k.label;
            c.drawText(label, k.box.centerX(), k.box.centerY() + (special ? 12 : 17), text);
        }
        kbBytes.clear();
        kbBitmap.copyPixelsToBuffer(kbBytes);
        kbBytes.rewind();
        return kbBytes;
    }

    /** Where a point on the settings picture is: row * 2 (left arrow) or row * 2 + 1 (right arrow), 100 reload, 101 close, -1 none. */
    int settingAt(float u, float v) {
        float x = u * SET_W, y = v * SET_H;
        if (y >= SET_ROW_TOP && y < SET_ROW_TOP + SETTING_LABELS.length * SET_ROW_H) {
            int row = (int) ((y - SET_ROW_TOP) / SET_ROW_H);
            if (x >= 300 && x < 400) {
                return row * 2;
            }
            if (x >= 620 && x < 720) {
                return row * 2 + 1;
            }
            return -1;
        }
        float footerTop = SET_ROW_TOP + SETTING_LABELS.length * SET_ROW_H + 15;
        if (y >= footerTop && y < SET_H - 10) {
            return x < SET_W / 2f ? SET_RELOAD : SET_CLOSE;
        }
        return -1;
    }

    /** The settings panel: a row per setting with its current value between two arrows, and two buttons at the bottom. */
    ByteBuffer drawSettings(String[] values, int hover) {
        Canvas c = new Canvas(setBitmap);
        c.drawColor(Color.rgb(20, 18, 34));
        text.setTextAlign(Paint.Align.LEFT);
        text.setColor(Color.WHITE);
        text.setTextSize(44);
        c.drawText("Settings", 28, 66, text);
        // credits, top right
        text.setTextAlign(Paint.Align.RIGHT);
        text.setColor(Color.rgb(150, 146, 190));
        text.setTextSize(23);
        c.drawText("Game by CHARCHER", SET_W - 22, 40, text);
        c.drawText("VR port by NICEGUY", SET_W - 22, 70, text);
        for (int i = 0; i < SETTING_LABELS.length; i++) {
            float top = SET_ROW_TOP + i * SET_ROW_H;
            text.setTextAlign(Paint.Align.LEFT);
            text.setColor(Color.rgb(205, 200, 235));
            text.setTextSize(32);
            c.drawText(SETTING_LABELS[i], 28, top + 55, text);
            for (int side = 0; side < 2; side++) {
                RectF arrow = side == 0 ? new RectF(310, top + 9, 395, top + 79) : new RectF(625, top + 9, 710, top + 79);
                fill.setColor(hover == i * 2 + side ? Color.rgb(250, 200, 60) : Color.rgb(70, 100, 150));
                c.drawRoundRect(arrow, 14, 14, fill);
                text.setTextAlign(Paint.Align.CENTER);
                text.setColor(hover == i * 2 + side ? Color.BLACK : Color.WHITE);
                text.setTextSize(44);
                c.drawText(side == 0 ? "<" : ">", arrow.centerX(), arrow.centerY() + 15, text);
            }
            text.setTextAlign(Paint.Align.CENTER);
            text.setColor(Color.WHITE);
            text.setTextSize(30);
            c.drawText(values[i], 510, top + 54, text);
        }
        float footerTop = SET_ROW_TOP + SETTING_LABELS.length * SET_ROW_H + 15;
        String[] buttons = {"Reload page", "Close"};
        for (int i = 0; i < 2; i++) {
            RectF box = new RectF(i * SET_W / 2f + 20, footerTop, (i + 1) * SET_W / 2f - 20, SET_H - 12);
            boolean on = hover == (i == 0 ? SET_RELOAD : SET_CLOSE);
            fill.setColor(on ? Color.rgb(250, 200, 60) : i == 1 ? Color.rgb(140, 50, 50) : Color.rgb(78, 66, 110));
            c.drawRoundRect(box, 14, 14, fill);
            text.setTextAlign(Paint.Align.CENTER);
            text.setColor(on ? Color.BLACK : Color.WHITE);
            text.setTextSize(34);
            c.drawText(buttons[i], box.centerX(), box.centerY() + 12, text);
        }
        text.setTextAlign(Paint.Align.CENTER);
        setBytes.clear();
        setBitmap.copyPixelsToBuffer(setBytes);
        setBytes.rewind();
        return setBytes;
    }

    /** Six big buttons on the left wrist: keyboard, pointer/game mode, settings, home, recenter, reload. */
    ByteBuffer drawWrist(boolean keyboardOpen, boolean pointer, boolean settingsOpen) {
        Canvas c = new Canvas(wrBitmap);
        c.drawColor(Color.rgb(20, 18, 34));
        text.setTextAlign(Paint.Align.CENTER);
        String[] names = {"Keyboard", pointer ? "Pointer\nmode" : "Game\nmode", "Settings", "Home", "Recenter", "Reload"};
        boolean[] lit = {keyboardOpen, pointer, settingsOpen, false, false, false};
        float cw = WR_W / 3f, ch = WR_H / 2f;
        for (int i = 0; i < 6; i++) {
            RectF box = new RectF((i % 3) * cw + 8, (i / 3) * ch + 8, (i % 3 + 1) * cw - 8, (i / 3 + 1) * ch - 8);
            fill.setColor(lit[i] ? Color.rgb(60, 130, 90) : Color.rgb(54, 48, 84));
            c.drawRoundRect(box, 18, 18, fill);
            edge.setColor(Color.rgb(160, 150, 220));
            c.drawRoundRect(box, 18, 18, edge);
            text.setColor(Color.WHITE);
            text.setTextSize(34);
            String[] lines = names[i].split("\n");
            float y = box.centerY() - (lines.length - 1) * 20 + 12;
            for (String line : lines) {
                c.drawText(line, box.centerX(), y, text);
                y += 40;
            }
        }
        wrBytes.clear();
        wrBitmap.copyPixelsToBuffer(wrBytes);
        wrBytes.rewind();
        return wrBytes;
    }
}

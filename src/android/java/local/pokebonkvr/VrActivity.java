package local.pokebonkvr;

import android.app.Activity;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.media.AudioManager;
import android.graphics.Canvas;
import android.graphics.SurfaceTexture;
import android.net.Uri;
import android.os.Bundle;
import android.os.Process;
import android.os.SystemClock;
import android.util.Log;
import android.view.Choreographer;
import android.view.InputDevice;
import android.view.KeyCharacterMap;
import android.view.KeyEvent;
import android.view.MotionEvent;
import android.view.Surface;
import android.view.WindowManager;
import android.webkit.ConsoleMessage;
import android.webkit.CookieManager;
import android.webkit.PermissionRequest;
import android.webkit.WebChromeClient;
import android.webkit.WebResourceRequest;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;
import android.widget.FrameLayout;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The VR screen. A WebView (kept at 1600 x 900 pixels) is drawn into a SurfaceTexture; the native side (xr.c) copies that
 * into the curved screen in VR, reads the Touch controllers and hands them back here every frame. In game mode the
 * controllers reach the page as a gamepad (see assets/shim.js); in pointer mode the right controller is a mouse and a
 * keyboard can be opened. Only PokeBonk's own sites can be opened.
 */
public class VrActivity extends Activity {
    private static final String TAG = "pokebonkvr";
    static volatile int SW = 1600, SH = 900;  // the picture shown in VR, in pixels; changed from the settings panel
    // The browser itself renders at VW x VH (the same shape, never bigger) and is stretched up to SW x SH when drawn, so
    // the big ultrawide sizes stay smooth: it is the whole page that is expensive to draw, not only the game.
    static volatile int VW = 1600, VH = 900;

    // the settings panel's choices (each list is stepped through with the panel's arrows)
    private static final int[][] RES = {{1600, 900}, {1920, 1080}, {2560, 1080}, {2560, 1440}, {3440, 1440}, {3840, 1080}};
    private static final String[] RES_NAMES = {"1600x900  16:9", "1920x1080  16:9", "2560x1080  21:9", "2560x1440  16:9",
            "3440x1440  21:9", "3840x1080  32:9"};
    // "Auto" (index 0) limits the game's own picture to about 1.8 million pixels, however big the screen is: the
    // big ultrawide sizes are shown by stretching a smaller picture, which keeps the game smooth
    private static final float[] SHARP = {1f, 1f, 0.75f, 0.5f};
    private static final String[] SHARP_NAMES = {"Auto", "Full", "Medium", "Low (fastest)"};
    private static final float AUTO_PIXELS = 1.8e6f;
    private static final int[] UI_CSS_HEIGHT = {900, 720, 576};  // the page's height in CSS pixels: more of them make everything smaller
    private static final String[] UI_NAMES = {"Small", "Normal", "Large"};
    private static final String[] THEMES = {"dark", "light"};
    private static final String[] THEME_NAMES = {"Dark", "Light"};
    private static final float[] GLOWS = {0f, 0.5f, 1f, 1.6f};
    private static final String[] GLOW_NAMES = {"Off", "Low", "Normal", "High"};
    private static final float[] ROOM_LIGHTS = {0.35f, 0.6f, 0.9f};
    private static final String[] ROOM_LIGHT_NAMES = {"Dim", "Normal", "Bright"};
    // the screen's brightness and contrast (1.0 is as the game draws it)
    private static final float[] BRIGHTS = {0.5f, 0.6f, 0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f, 1.3f};
    private static final float[] CONTRASTS = {0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f, 1.3f};
    private int brightIdx = 5, contrastIdx = 3;
    private boolean unobstructed = true;  // "screen has no obstructions": hands stay behind the screen; unticked, they show over it
    private int hoverMenu = -1;
    private String updateLabel = "Check for\nupdates";
    private static final Pattern ZONE_URL = Pattern.compile("/assets/(?:env/([a-z0-9_]+)/|(daycare)/)");
    private int resIdx, sharpIdx, uiIdx = 1, themeIdx, glowIdx = 2;
    // Room: 0 = follows the game (Auto), 1 = Off (the plain dark floor grid), 2 = the main-menu room, 3.. = a zone (Rooms.id(i - 3))
    private int roomIdx, roomLightIdx = 1;
    private static final long MENU_DELAY_MS = 2500;
    private volatile boolean menuKnown;    // the page says a menu is showing (only known while a gamepad is in use)
    private volatile long menuSince;
    private volatile long pageStartedAt;
    private volatile String autoZone;      // the zone the game last asked pictures of
    private String shownRoom = "?";        // what the VR side is showing now ("" none, "lobby", or a zone id)
    private int roomToken;                 // a newer choice makes an older, slower picture load give up
    private final java.util.concurrent.ExecutorService roomLoader = java.util.concurrent.Executors.newSingleThreadExecutor();
    private boolean settingsOpen;
    private int hoverSet = -1;
    private SurfaceTexture screenTex;
    private SharedPreferences prefs;
    static final String HOME = "https://pokebonk.com/?lang=en&touch=0";  // touch=0: no on-screen touch controls

    static {
        try {
            System.loadLibrary("openxr_loader");
        } catch (Throwable t) {
            Log.e(TAG, "openxr_loader: " + t);
        }
        System.loadLibrary("pokebonkxr");
    }

    private static native void nativeStart(VrActivity activity);

    private static native void nativeStop();

    private static native void nativeSetPanel(int id, int w, int h, ByteBuffer rgba);

    private static native void nativeSetUi(boolean keyboardOpen, boolean pointerMode, boolean settingsOpen);

    private static native void nativeSetScreen(int width, int height);

    private static native void nativeSetLook(float glow);

    private static native void nativeSetDisplay(float brightness, float contrast, boolean handsOverScreen);

    private static native void nativeRecenter();

    private static native void nativeSetTutorial(boolean on);

    private static native void nativeSetBall(int skin);

    private static native void nativeSetControllerModel(int hand, float[] verts, float[] head, int w, int h, ByteBuffer tex);

    private static native void nativeSetRoom(int slot, int width, int height, java.nio.ByteBuffer pixels);

    private static native void nativeSetRoomTheme(float[] colours, float light, boolean on, boolean lobby);

    private static native void nativeSetModels(float[] verts, int[] ranges, float[] place, int count);

    private static native void nativeSetSprites(float[] rects, float[] frames, int[] ranges, int atlasWidth, int atlasHeight);

    private static volatile VrActivity instance;

    private WebView web;
    private FrameLayout root;
    private Surface surface;
    private String shim = "";
    private volatile boolean running;
    private final Panels panels = new Panels();

    // what the user sees and does
    private boolean keyboardOpen;
    private boolean pointerMode;
    private boolean shift;
    private int hoverKey = -1;

    // controller state, written by the VR thread
    private volatile float[] latest;
    private boolean trigDown, mouseDown, bothClicksDown, padSent, dragging;
    private float pressX, pressY;
    private float lastX, lastY;
    private long downTime;
    private String lastPadJs = "";

    // diagnostics
    private long statsAt;
    private int drawn;

    /** Status lines go to the system log only (nothing is stored or sent anywhere). */
    private void addDiag(String line) {
        Log.d(TAG, line);
    }

    /** The credits card shown on the big screen for a few seconds while the game gets ready. */
    private static final String SPLASH_HTML = "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
            + "<style>html,body{margin:0;height:100%;background:radial-gradient(ellipse at 50% 40%,#2b2760,#0d0c1f 70%);"
            + "font-family:sans-serif;color:#fff;overflow:hidden}"
            + ".w{height:100%;display:flex;flex-direction:column;align-items:center;justify-content:center;text-align:center}"
            + ".ball{width:17vh;height:17vh;border-radius:50%;border:1.1vh solid #1c1a22;box-sizing:border-box;position:relative;overflow:hidden;"
            + "background:linear-gradient(#ee4038 0 48%,#1c1a22 48% 52%,#f4f4f8 52%);box-shadow:0 1vh 4vh #0008;margin-bottom:5vh}"
            + ".ball:after{content:'';position:absolute;left:50%;top:50%;width:5.6vh;height:5.6vh;margin:-2.8vh;border-radius:50%;"
            + "background:#f4f4f8;border:1vh solid #1c1a22;box-sizing:border-box}"
            + "h1{font-size:9vh;margin:0 0 5vh;letter-spacing:.3vh}"
            + ".c{font-size:4.4vh;margin:1.2vh 0;color:#d8d4f4}.c b{color:#ffd24a;letter-spacing:.2vh}"
            + ".l{margin-top:9vh;font-size:3vh;color:#8a86b4}</style>"
            + "<div class=w><div class=ball></div><h1>PokeBonk VR</h1>"
            + "<div class=c>Game by <b>CHARCHER</b></div><div class=c>VR port by <b>NICEGUY</b></div>"
            + "<div class=l>Loading the game&hellip;</div></div>";
    private static final long SPLASH_MS = 3500;

    private static byte[] readAll(InputStream in) throws java.io.IOException {
        java.io.ByteArrayOutputStream out = new java.io.ByteArrayOutputStream();
        byte[] buffer = new byte[1 << 16];
        int n;
        while ((n = in.read(buffer)) > 0) {
            out.write(buffer, 0, n);
        }
        return out.toByteArray();
    }

    private static boolean isSplash(String url) {
        return url == null || url.startsWith("about:") || url.startsWith("data:");
    }
    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        instance = this;
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        try (InputStream in = getAssets().open("shim.js")) {
            shim = new String(readAll(in), StandardCharsets.UTF_8);
        } catch (Exception e) {
            Log.e(TAG, "no shim.js: " + e);
        }
        prefs = getSharedPreferences("settings", MODE_PRIVATE);
        resIdx = clampIdx(prefs.getInt("res", 0), RES.length);
        sharpIdx = clampIdx(prefs.getInt("sharp", 0), SHARP.length);
        uiIdx = clampIdx(prefs.getInt("ui", 1), UI_CSS_HEIGHT.length);
        themeIdx = clampIdx(prefs.getInt("theme", 0), THEMES.length);
        glowIdx = clampIdx(prefs.getInt("glow", 2), GLOWS.length);
        roomIdx = clampIdx(prefs.getInt("room", 0), Rooms.count() + 3);
        roomLightIdx = clampIdx(prefs.getInt("roomlight", 1), ROOM_LIGHTS.length);
        brightIdx = clampIdx(prefs.getInt("bright", 5), BRIGHTS.length);
        contrastIdx = clampIdx(prefs.getInt("contrast", 3), CONTRASTS.length);
        unobstructed = prefs.getBoolean("unobstructed", true);
        playMs = prefs.getLong("playMs", 0);
        ballIdx = Math.max(0, Math.min(prefs.getInt("ball", 0), Math.max(0, ballsUnlocked() - 1)));
        nativeSetBall(ballIdx);
        SW = RES[resIdx][0];
        SH = RES[resIdx][1];
        computeView();
        nativeSetScreen(SW, SH);
        nativeSetLook(GLOWS[glowIdx]);
        pushDisplay();
        loadControllerModels();
        registerInstallReceiver();
        buildWebView();
        root = new FrameLayout(this);
        root.addView(web, new FrameLayout.LayoutParams(VW, VH));
        setContentView(root);
        if (!prefs.getBoolean("tutorialDone", false)) {  // the first time: the setup guide opens by itself
            tutorialActive = true;
            tutStep = 0;
            settingsOpen = true;
            nativeSetTutorial(true);
        }
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
        nativeStart(this);
        updateRoom();
        web.loadDataWithBaseURL(null, SPLASH_HTML, "text/html", "utf-8", null);
        final android.os.Handler ticker = new android.os.Handler(getMainLooper());
        ticker.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (instance != VrActivity.this) {
                    return;
                }
                if (resumedAt > 0) {
                    playTick();
                }
                ticker.postDelayed(this, 30000);
            }
        }, 30000);
        new android.os.Handler(getMainLooper()).postDelayed(() -> {
            if (instance == this && web != null) {
                web.loadUrl(HOME);
            }
        }, SPLASH_MS);
    }

    // ---- rooms ---------------------------------------------------------------------------------------------------

    /** The game asked for a picture of this zone (called on the UI thread). */
    private void zoneSeen(String zone) {
        if (zone.equals(autoZone) || Rooms.indexOf(zone) < 0) {
            return;
        }
        if (SystemClock.uptimeMillis() - pageStartedAt < 8000) {
            return;  // the sign-in screen's backdrop loads a few zones when the page opens: not the zone being played
        }
        autoZone = zone;
        addDiag("room: the game is in zone " + zone + " (room setting " + roomName() + ")");
        if (roomIdx == 0) {
            updateRoom();
        }
    }

    /**
     * The page tells what the game's gamepad marker says: 1 = playing, 0 = a menu is showing, -1 = unknown (no gamepad in
     * use, so a pointer user's play and menus look the same). Only a known, lasting menu changes the Auto room to the main menu.
     */
    private void playStateChanged(int state) {
        boolean menu = state == 0;
        addDiag("room: play state " + state + (menu ? " (menu)" : state == 1 ? " (playing)" : " (unknown)") + ", room setting " + roomName());
        menuKnown = menu;
        if (menu) {
            menuSince = SystemClock.uptimeMillis();
            web.postDelayed(this::updateRoom, MENU_DELAY_MS + 100);  // a short menu during play keeps the zone
        }
        if (roomIdx == 0) {
            updateRoom();
        }
    }
    private String roomName() {
        return roomIdx == 0 ? "Auto" : roomIdx == 1 ? "Off" : roomIdx == 2 ? "Main menu" : Rooms.name(roomIdx - 3);
    }

    /** Shows the room the settings and the game ask for, loading its pictures first if they are new. */
    private void updateRoom() {
        final String want;  // "" = no room at all; "lobby" = the main-menu room
        if (roomIdx == 1) {
            want = "";
        } else if (roomIdx == 2) {
            want = "lobby";
        } else if (roomIdx == 0) {
            boolean inMenu = menuKnown && SystemClock.uptimeMillis() - menuSince >= MENU_DELAY_MS;
            want = !inMenu && autoZone != null ? autoZone : "lobby";
        } else {
            want = Rooms.id(roomIdx - 3);
        }
        final float light = ROOM_LIGHTS[roomLightIdx];
        final boolean lobby = "lobby".equals(want);
        if (want.equals(shownRoom)) {
            nativeSetRoomTheme(Rooms.colours(want), light, !want.isEmpty(), lobby);  // only the brightness may have changed
            return;
        }
        shownRoom = want;
        final int token = ++roomToken;
        if (want.isEmpty()) {
            nativeSetRoomTheme(Rooms.colours("lobby"), light, false, false);
            return;
        }
        final String[] files = Rooms.files(want);
        // the colours show at once (sky and plain floor); the pictures follow when they have been loaded
        nativeSetRoomTheme(Rooms.colours(want), light, true, lobby);
        for (int slot = 0; slot < 5; slot++) {
            nativeSetRoom(slot, 0, 0, null);
        }
        nativeSetModels(null, null, null, 0);
        final java.io.File dir = new java.io.File(getFilesDir(), "rooms");
        dir.mkdirs();
        roomLoader.execute(() -> {
            Rooms.Pic[] pics = new Rooms.Pic[4];
            for (int slot = 0; slot < 4; slot++) {
                pics[slot] = Rooms.load(dir, files[slot]);
            }
            runOnUiThread(() -> {  // the floor and mountains first, so the room is there while the props load
                if (token != roomToken) {
                    return;  // another room was chosen while these were loading
                }
                for (int slot = 0; slot < 4; slot++) {
                    nativeSetRoom(slot, pics[slot].w, pics[slot].h, pics[slot].pixels);
                }
            });
            final Rooms.Atlas atlas = Rooms.buildAtlas(dir, want);
            final Rooms.Models models = Rooms.buildModels(dir, want);
            runOnUiThread(() -> {
                if (token != roomToken) {
                    return;
                }
                if (models != null) {
                    nativeSetModels(models.verts, models.ranges, models.place, models.place.length / 3);
                }
                if (atlas != null) {
                    nativeSetSprites(atlas.rects, atlas.frames, atlas.ranges, Rooms.Atlas.W, Rooms.Atlas.H);
                    nativeSetRoom(4, Rooms.Atlas.W, Rooms.Atlas.H, atlas.pixels);
                }
                addDiag(String.format(Locale.ROOT, "room: %s ready, pictures ground=%dx%d path=%dx%d far=%dx%d near=%dx%d props=%s", want,
                        pics[0].w, pics[0].h, pics[1].w, pics[1].h, pics[2].w, pics[2].h, pics[3].w, pics[3].h,
                        atlas == null ? "none" : (atlas.ranges[1] + atlas.ranges[3] + atlas.ranges[5] + atlas.ranges[7] + atlas.ranges[9]) + " sprites (trees "
                                + atlas.ranges[1] + ", small " + atlas.ranges[3] + ", landmarks " + atlas.ranges[5] + ", items " + atlas.ranges[7]
                                + ", pokemon " + atlas.ranges[9] + ")") + ", landmarks=" + (models == null ? "none" : models.names + " (" + models.verts.length / 9 + " corners)"));
            });
        });
    }
    private void buildWebView() {
        web = new WebView(this) {
            @Override
            public boolean onCheckIsTextEditor() {
                return false;  // typing comes from the VR keyboard as key events; no system keyboard window
            }
        };
        WebSettings s = web.getSettings();
        s.setJavaScriptEnabled(true);
        s.setDomStorageEnabled(true);
        s.setMediaPlaybackRequiresUserGesture(false);
        s.setUseWideViewPort(true);
        s.setLoadWithOverviewMode(true);
        s.setSupportZoom(false);
        s.setBuiltInZoomControls(false);
        s.setSupportMultipleWindows(false);
        s.setJavaScriptCanOpenWindowsAutomatically(true);
        // The browser keeps its real identity: claiming to be a desktop PC while being an Android WebView is what the
        // "I am human" check rejects. The game gets its desktop layout from the shim and from ?touch=0 instead.
        Log.i(TAG, "user agent: " + s.getUserAgentString());
        CookieManager cookies = CookieManager.getInstance();
        cookies.setAcceptCookie(true);
        cookies.setAcceptThirdPartyCookies(web, true);
        web.setFocusable(true);
        web.setFocusableInTouchMode(true);
        web.setBackgroundColor(0xFF000000);
        web.setWebViewClient(new WebViewClient() {
            @Override
            public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                boolean ok = allowed(r.getUrl());
                if (!ok) {
                    Log.i(TAG, "blocked: " + r.getUrl());
                }
                return !ok;
            }

            @Override
            public void onLoadResource(WebView v, String url) {
                // which zone the game is in shows in which zone's pictures it asks for
                if (url != null && (url.contains("/assets/env/") || url.contains("/assets/daycare/"))) {
                    Matcher m = ZONE_URL.matcher(url);
                    if (m.find()) {
                        zoneSeen(m.group(1) != null ? m.group(1) : "daycare");
                    }
                }
            }

            @Override
            public void onPageStarted(WebView v, String url, Bitmap icon) {
                if (isSplash(url)) {
                    return;
                }
                padSent = false;
                audioTaps = 0;
                pageStartedAt = SystemClock.uptimeMillis();
                v.evaluateJavascript(pageConfig() + shim, null);
            }

            @Override
            public void onPageFinished(WebView v, String url) {
                if (isSplash(url)) {
                    return;
                }
                padSent = false;
                v.evaluateJavascript(pageConfig() + shim, null);
                giveFocus();
                // if the page started before the script was in (so it chose its light look), switch an automatic theme to dark
                if (themeIdx == 0) {
                    v.evaluateJavascript("try{var h=document.documentElement;if(h&&h.dataset.themePref==='auto'&&h.dataset.theme==='light')"
                            + "{h.dataset.theme='dark';var m=document.querySelector('meta[name=color-scheme]');if(m)m.setAttribute('content','dark');}}catch(e){}", null);
                }
                Log.i(TAG, "page loaded: " + url);
            }
        });
        web.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onConsoleMessage(ConsoleMessage m) {
                String text = m.message() == null ? "" : m.message();
                if (text.startsWith("QVRAUDIO ")) {
                    audioNote(text.substring(9).trim());
                    return true;
                }
                if (text.startsWith("QVRPLAY ")) {
                    try { playStateChanged(Integer.parseInt(text.substring(8).trim())); } catch (NumberFormatException ignored) { }
                    return true;
                }
                if (text.startsWith("QVR ")) {
                    addDiag("page " + text.substring(4));
                    return true;
                }
                if (m.messageLevel() == ConsoleMessage.MessageLevel.ERROR
                        || text.toLowerCase(Locale.ROOT).contains("turnstile") || text.toLowerCase(Locale.ROOT).contains("cloudflare")) {
                    Log.w(TAG, "page error: " + m.message() + " (" + m.sourceId() + ":" + m.lineNumber() + ")");
                }
                return true;
            }

            @Override
            public void onPermissionRequest(PermissionRequest request) {
                request.deny();
            }
        });
    }

    /** The page counts as focused (a page with focus is allowed to start its sound), without anyone having to click it first. */
    private void giveFocus() {
        if (web == null) {
            return;
        }
        web.requestFocus();
        web.dispatchWindowFocusChanged(true);
        web.onResume();
    }

    private int audioTaps;
    private long audioTapAt;

    /**
     * The page says its loading screen is over and sound has not started (the game only wakes its audio on a real click or key).
     * One finger tap on an empty spot (the page picks the spot) counts as that click, so music and sounds play from the start.
     * Taps are only sent while no pointer press is going on, and only a few times per page.
     */
    private void audioNote(String note) {
        if (note.startsWith("tap ")) {
            String[] p = note.split(" ");
            if (p.length >= 3 && audioTaps < 4 && !mouseDown && SystemClock.uptimeMillis() - audioTapAt > 2500) {
                try {
                    float u = Float.parseFloat(p[1]), v = Float.parseFloat(p[2]);
                    audioTaps++;
                    audioTapAt = SystemClock.uptimeMillis();
                    giveFocus();
                    final float x = u * VW, y = v * VH;
                    mouse(true, x, y);
                    web.postDelayed(() -> mouse(false, x, y), 110);
                    addDiag("audio: tapped an empty spot to start the sound (" + note + ")");
                } catch (NumberFormatException ignored) {
                }
            }
        } else {
            addDiag("audio: " + note);
        }
    }

    /** The phone browser string, turned into a desktop one so the game shows its desktop layout. */
    private static String desktopAgent(String phone) {
        Matcher m = Pattern.compile("Chrome/([0-9.]+)").matcher(phone == null ? "" : phone);
        String version = m.find() ? m.group(1) : "120.0.0.0";
        return "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/" + version
                + " Safari/537.36";
    }

    /** PokeBonk's own sites, plus the few related pages its links and sign-in use. */
    private static boolean allowed(Uri u) {
        String scheme = u.getScheme();
        if (scheme == null) {
            return false;
        }
        if (scheme.equals("about")) {
            return true;
        }
        if (!scheme.equals("https") && !scheme.equals("http")) {
            return false;
        }
        String host = u.getHost() == null ? "" : u.getHost().toLowerCase(Locale.ROOT);
        String[] sites = {"pokebonk.com", "pokebonk.gg", "discord.com", "ko-fi.com", "x.com", "github.com",
                "challenges.cloudflare.com"};
        for (String site : sites) {
            if (host.equals(site) || host.endsWith("." + site)) {
                return true;
            }
        }
        return false;
    }

    // ---- called from the native VR thread ----------------------------------------------------------------------

    /** Native has an OpenGL texture for the screen: wrap it in a SurfaceTexture the WebView can draw into. */
    static SurfaceTexture createScreen(int texture, int w, int h) {
        SurfaceTexture st = new SurfaceTexture(texture);
        st.setDefaultBufferSize(w, h);
        final VrActivity a = instance;
        if (a != null) {
            a.runOnUiThread(() -> a.startScreen(st));
        }
        return st;
    }

    static void onInput(float[] s) {
        final VrActivity a = instance;
        if (a == null) {
            return;
        }
        a.latest = s.clone();
    }

    static void onExit() {
        final VrActivity a = instance;
        if (a != null) {
            a.runOnUiThread(a::finish);
        }
    }

    // ---- UI thread ----------------------------------------------------------------------------------------------

    private void startScreen(SurfaceTexture st) {
        screenTex = st;
        surface = new Surface(st);
        running = true;
        statsAt = SystemClock.uptimeMillis();
        Choreographer.getInstance().postFrameCallback(new Choreographer.FrameCallback() {
            @Override
            public void doFrame(long nanos) {
                if (!running) {
                    return;
                }
                tick();
                Choreographer.getInstance().postFrameCallback(this);
            }
        });
        Log.i(TAG, "screen started");
    }

    private long lastDraw;

    private void tick() {
        long now = SystemClock.uptimeMillis();
        if (now - lastDraw >= 14) {  // about 60 pictures a second is plenty for the page
            lastDraw = now;
            try {
                Canvas c = surface.lockHardwareCanvas();
                try {
                    if (VW != SW || VH != SH) {  // the browser renders smaller than the picture: stretch it up
                        c.scale((float) SW / VW, (float) SH / VH);
                    }
                    web.draw(c);
                } finally {
                    surface.unlockCanvasAndPost(c);
                }
                drawn++;
            } catch (RuntimeException e) {
                Log.w(TAG, "draw failed: " + e);
            }
        }
        float[] s = latest;
        if (s != null) {
            handleInput(s);
        }
        if (now - statsAt >= 5000) {
            Log.i(TAG, String.format(Locale.ROOT, "web pictures per second: %.1f, pointer mode %b, keyboard %b",
                    drawn * 1000f / (now - statsAt), pointerMode, keyboardOpen));
            StringBuilder held = new StringBuilder();
            if (s != null) {
                for (int i = 0; i < 17; i++) {
                    if (s[i] > 0.5f) {
                        held.append(i).append(' ');
                    }
                }
            }
            addDiag(String.format(Locale.ROOT, "app: pointerMode=%b keyboard=%b pictures/s=%.1f controllerHeld=[%s] stick=%.2f,%.2f trig=%.2f"
                            + " rightStickY=%.2f picture=%dx%d browser=%dx%d scrollSteps=%d sentAsWheel=%d room=%s autoZone=%s",
                    pointerMode, keyboardOpen, drawn * 1000f / (now - statsAt), held.toString().trim(),
                    s == null ? 0f : s[17], s == null ? 0f : s[18], s == null ? 0f : s[24],
                    s == null ? 0f : s[25], SW, SH, VW, VH, scrollSent, scrollWheel, shownRoom, autoZone));
            scrollSent = 0;
            scrollWheel = 0;
            drawn = 0;
            statsAt = now;
        }
    }

    private void handleInput(float[] s) {
        // pointer mode is "a hand is holding the Poke Ball" (the VR side works that out from where the hands are)
        boolean holding = s[27] >= 0f;
        if (holding != pointerMode) {
            setPointerMode(holding);
        }
        if (tutorialActive) {
            tutorialPose(holding);
        }

        if (pointerMode) {
            sendPad(null);
            handlePointer(s);
        } else {
            releaseMouse();
            trigDown = false;
            if (hoverKey != -1) {
                hoverKey = -1;
                redrawKeyboard();
            }
            sendPad(tutorialActive ? null : s);  // the game does not get button presses while the guide is open
        }
    }

    // ---- the first-run setup guide (drawn on the settings panel's picture, in front of the player) ------------------

    // ---- pointer ball skins: unlocked by hours spent in the app ----------------------------------------------------

    static final String[] BALL_NAMES = {"Poke Ball", "Great Ball", "Ultra Ball", "Premier Ball", "Luxury Ball", "Heal Ball",
            "Net Ball", "Nest Ball", "Dive Ball", "Repeat Ball", "Timer Ball", "Quick Ball", "Dusk Ball", "Cherish Ball",
            "Master Ball"};
    /** Hours in the app that unlock each one. The Master Ball takes sixty. */
    static final double[] BALL_HOURS = {0, 1, 3, 5, 8, 11, 15, 19, 23, 27, 32, 38, 44, 52, 60};
    private int ballIdx;
    private long playMs;          // time spent in the app so far, saved
    private long resumedAt;       // when this stretch began (0 while paused)
    private String ballNote;      // "New ball unlocked: ..." for the menu

    private long totalPlayMs() {
        return playMs + (resumedAt > 0 ? SystemClock.elapsedRealtime() - resumedAt : 0);
    }

    private int ballsUnlocked() {
        double hours = totalPlayMs() / 3600000.0;
        int n = 0;
        for (int i = 0; i < BALL_HOURS.length; i++) {
            if (hours >= BALL_HOURS[i]) {
                n = i + 1;
            }
        }
        return n;
    }

    /** Called every half minute: saves the time and announces a ball that has just been unlocked. */
    private void playTick() {
        int seen = prefs.getInt("ballsSeen", 1);
        int now = ballsUnlocked();
        SharedPreferences.Editor e = prefs.edit();
        e.putLong("playMs", totalPlayMs());
        if (now > seen) {
            ballNote = "New ball unlocked: " + BALL_NAMES[now - 1] + "!";
            e.putInt("ballsSeen", now);
            redrawMenu();
        }
        e.apply();
    }

    /** The "Pointer ball" row shows the chosen ball. */
    private String ballValue() {
        return BALL_NAMES[ballIdx];
    }

    private String ballUnlockHint() {
        int n = ballsUnlocked();
        if (n >= BALL_NAMES.length) {
            return "All balls unlocked!";
        }
        double hoursLeft = BALL_HOURS[n] - totalPlayMs() / 3600000.0;
        String left = hoursLeft >= 1 ? Math.round(hoursLeft) + " h" : Math.max(1, Math.round(hoursLeft * 60)) + " min";
        return "Next: " + BALL_NAMES[n] + " in " + left;
    }

    private boolean tutorialActive;
    private int tutStep;
    private boolean tutSawRelease;
    private int hoverTut = -1;
    private boolean tutLastHolding;

    private void startTutorial() {
        tutorialActive = true;
        tutStep = 0;
        tutSawRelease = false;
        hoverTut = -1;
        keyboardOpen = false;
        settingsOpen = true;
        nativeSetTutorial(true);
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
    }

    private void finishTutorial() {
        tutorialActive = false;
        settingsOpen = false;
        hoverTut = -1;
        hoverSet = -1;
        prefs.edit().putBoolean("tutorialDone", true).apply();
        nativeSetTutorial(false);
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
    }

    /** The guide's steps that wait for the player to grab or put back the Poke Ball move on by themselves. */
    private void tutorialPose(boolean holding) {
        boolean changed = holding != tutLastHolding;
        tutLastHolding = holding;
        if (tutStep == Tutorial.GRAB && holding) {
            tutStep = Tutorial.POINTER;
            changed = true;
        } else if (tutStep == Tutorial.POINTER && !holding) {
            tutStep = Tutorial.GRAB;  // let go before clicking Next: there is no pointer to click with, so ask again
            changed = true;
        } else if (tutStep == Tutorial.PUT_BACK) {
            if (!holding && !tutSawRelease) {
                tutSawRelease = true;
                changed = true;
            } else if (holding && tutSawRelease) {
                tutStep = Tutorial.MAP;
                changed = true;
            }
        }
        if (changed) {
            redrawSettings();
        }
    }

    private int tutControl(Tutorial.Step st) {
        return st.row < 0 ? Panels.CTRL_NONE : st.row == Panels.CHECK_ROW ? Panels.CTRL_TOGGLE : Panels.CTRL_ARROWS;
    }

    private void drawTutorialPanel() {
        Tutorial.Step st = Tutorial.STEPS[tutStep];
        int total = Tutorial.STEPS.length;
        boolean last = tutStep == total - 1;
        String label = st.row >= 0 ? Panels.SETTING_LABELS[st.row].replace("\n", " ") : null;
        String value = st.row >= 0 ? settingValues()[st.row] : null;
        String status = null;
        if (tutStep == Tutorial.GRAB) {
            status = "Waiting for you to grab the Poke Ball...";
        } else if (tutStep == Tutorial.PUT_BACK) {
            status = tutSawRelease ? "Now grab the Poke Ball again" : "Waiting for you to put it back...";
        } else if (!pointerMode) {
            status = "Grab the Poke Ball again to continue";
        } else if (st.row == Panels.BALL_ROW) {
            status = ballUnlockHint();
        }
        if (tutStep == Tutorial.MAP) {
            nativeSetPanel(2, Panels.SET_W, Panels.SET_H, panels.drawControlsMap(tutStep, total, true, hoverTut));
            return;
        }
        nativeSetPanel(2, Panels.SET_W, Panels.SET_H, panels.drawTutorial(st.title, st.body, tutStep, total, tutControl(st), label,
                value, tutStep >= Tutorial.MAP, st.wait ? null : last ? "Let's bonk!" : "Next", status,
                !st.wait && !last, hoverTut));
    }

    private void tutorialPointer(float u, float v, boolean click) {
        Tutorial.Step st = Tutorial.STEPS[tutStep];
        boolean last = tutStep == Tutorial.STEPS.length - 1;
        int code = panels.tutorialAt(u, v, tutControl(st), tutStep >= Tutorial.MAP, !st.wait, !st.wait && !last);
        if (code != hoverTut) {
            hoverTut = code;
            redrawSettings();
        }
        if (!click || code < 0) {
            return;
        }
        switch (code) {
            case Panels.TUT_BACK:
                tutStep = tutStep == Tutorial.MAP ? Tutorial.POINTER : tutStep - 1;
                break;
            case Panels.TUT_NEXT:
                if (last) {
                    finishTutorial();
                    return;
                }
                tutStep++;
                tutSawRelease = false;
                break;
            case Panels.TUT_SKIP:
                finishTutorial();
                return;
            case Panels.TUT_LEFT:
                changeSetting(st.row * 2);
                return;
            default:  // right arrow or the tick box
                changeSetting(st.row * 2 + 1);
                return;
        }
        hoverTut = -1;
        redrawSettings();
    }

    // ---- gamepad ------------------------------------------------------------------------------------------------

    private void sendPad(float[] s) {
        StringBuilder js = new StringBuilder("window.__qpad&&__qpad([");
        for (int i = 0; i < 17; i++) {
            js.append(i == 0 ? "" : ",").append(String.format(Locale.ROOT, "%.2f", s == null ? 0f : s[i]));
        }
        js.append("],[");
        for (int i = 0; i < 4; i++) {
            js.append(i == 0 ? "" : ",").append(String.format(Locale.ROOT, "%.2f", s == null ? 0f : s[17 + i]));
        }
        js.append("])");
        String text = js.toString();
        if (!padSent || !text.equals(lastPadJs)) {
            web.evaluateJavascript(text, null);
            lastPadJs = text;
            padSent = true;
        }
    }

    // ---- pointer, mouse and keyboard ------------------------------------------------------------------------------

    private void handlePointer(float[] s) {
        int panel = (int) s[21];
        float u = s[22], v = s[23];
        // the trigger or the lower face button (A, or X on the left) of the hand holding the Poke Ball clicks
        boolean trig = s[24] > (trigDown ? 0.35f : 0.6f) || s[28] > 0.5f;
        boolean edgeDown = trig && !trigDown;
        trigDown = trig;

        if (panel == 4) {  // the menu on the right
            releaseMouse();
            int b = panels.menuAt(u, v);
            if (b != hoverMenu) {
                hoverMenu = b;
                redrawMenu();
            }
            if (edgeDown && b >= 0) {
                menuClick(b);
            }
            return;
        }
        if (hoverMenu != -1) {
            hoverMenu = -1;
            redrawMenu();
        }

        if (panel == 2) {  // keyboard
            releaseMouse();
            int k = panels.keyAt(u, v);
            if (k != hoverKey) {
                hoverKey = k;
                redrawKeyboard();
            }
            if (edgeDown && k >= 0) {
                pressKey(panels.keys[k]);
            }
            return;
        }
        if (hoverKey != -1) {
            hoverKey = -1;
            redrawKeyboard();
        }
        if (panel == 3 && tutorialActive) {  // the setup guide
            releaseMouse();
            tutorialPointer(u, v, edgeDown);
            return;
        }
        if (hoverTut != -1) {
            hoverTut = -1;
            redrawSettings();
        }
        if (panel == 3) {  // the settings panel
            releaseMouse();
            int code = panels.settingAt(u, v);
            if (code != hoverSet) {
                hoverSet = code;
                redrawSettings();
            }
            if (edgeDown && code >= 0) {
                changeSetting(code);
            }
            return;
        }
        if (hoverSet != -1) {
            hoverSet = -1;
            redrawSettings();
        }
        if (panel == 1) {  // the screen
            float x = u * VW, y = v * VH;
            if (edgeDown) {
                web.requestFocus();
                mouseMove(x, y, false);  // let the page see the pointer arrive before the press
                mouse(true, x, y);
            } else if (mouseDown && !trig) {
                // keep a quick tap down for a moment so the page sees a real press, and let go where it was pressed
                if (SystemClock.uptimeMillis() - downTime >= 90) {
                    mouse(false, pressX, pressY);
                }
            } else if (mouseDown) {
                // hold still while pressed (a shaky hand must not turn a click into a scroll) until a deliberate drag
                if (!dragging && Math.hypot(x - pressX, y - pressY) > 45) {
                    dragging = true;
                }
                if (dragging) {
                    mouseMove(x, y, true);
                }
            } else {
                mouseMove(x, y, false);
            }
            float scroll = s[25];
            if (Math.abs(scroll) > 0.2f) {
                scroll(x, y, u, v, scroll);
            }
        } else if (mouseDown && !trig) {
            mouse(false, pressX, pressY);
        }
    }

    private void releaseMouse() {
        if (mouseDown) {
            mouse(false, pressX, pressY);
        }
    }

    /** A hover or wheel event from a mouse (touch has no hover, so those stay mouse events). */
    private MotionEvent mouseEvent(int action, float x, float y, int buttons, float wheel) {
        MotionEvent.PointerProperties[] props = {new MotionEvent.PointerProperties()};
        props[0].id = 0;
        props[0].toolType = MotionEvent.TOOL_TYPE_MOUSE;
        MotionEvent.PointerCoords[] coords = {new MotionEvent.PointerCoords()};
        coords[0].x = x;
        coords[0].y = y;
        coords[0].pressure = buttons != 0 ? 1f : 0f;
        coords[0].size = 1f;
        if (wheel != 0) {
            coords[0].setAxisValue(MotionEvent.AXIS_VSCROLL, wheel);
        }
        long now = SystemClock.uptimeMillis();
        return MotionEvent.obtain(now, now, action, 1, props, coords, 0, buttons, 1f, 1f, 0, 0,
                InputDevice.SOURCE_MOUSE, 0);
    }

    /** A finger on the screen: presses and drags are sent as taps, which pages (and Cloudflare's check) accept most readily. */
    private MotionEvent touchEvent(int action, float x, float y) {
        MotionEvent.PointerProperties[] props = {new MotionEvent.PointerProperties()};
        props[0].id = 0;
        props[0].toolType = MotionEvent.TOOL_TYPE_FINGER;
        MotionEvent.PointerCoords[] coords = {new MotionEvent.PointerCoords()};
        coords[0].x = x;
        coords[0].y = y;
        coords[0].pressure = action == MotionEvent.ACTION_UP ? 0f : 1f;
        coords[0].size = 0.1f;
        return MotionEvent.obtain(downTime, SystemClock.uptimeMillis(), action, 1, props, coords, 0, 0, 1f, 1f, 0, 0,
                InputDevice.SOURCE_TOUCHSCREEN, 0);
    }

    private void mouse(boolean down, float x, float y) {
        lastX = x;
        lastY = y;
        if (down) {
            downTime = SystemClock.uptimeMillis();
            pressX = x;
            pressY = y;
            dragging = false;
            MotionEvent e = touchEvent(MotionEvent.ACTION_DOWN, x, y);
            web.dispatchTouchEvent(e);
            e.recycle();
            mouseDown = true;
        } else if (mouseDown) {
            MotionEvent e = touchEvent(MotionEvent.ACTION_UP, x, y);
            web.dispatchTouchEvent(e);
            e.recycle();
            mouseDown = false;
            dragging = false;
            downTime = 0;
        }
    }

    private void mouseMove(float x, float y, boolean held) {
        if (Math.abs(x - lastX) < 0.5f && Math.abs(y - lastY) < 0.5f) {
            return;
        }
        lastX = x;
        lastY = y;
        if (held) {
            MotionEvent e = touchEvent(MotionEvent.ACTION_MOVE, x, y);
            web.dispatchTouchEvent(e);
            e.recycle();
        } else {
            MotionEvent e = mouseEvent(MotionEvent.ACTION_HOVER_MOVE, x, y, 0, 0);
            web.dispatchGenericMotionEvent(e);
            e.recycle();
        }
    }

    /**
     * Right stick scrolls what is under the pointer. The page scrolls the list or panel itself (see __qscroll in the script),
     * which is smooth and reliable; if there is nothing scrollable there (for example the game's own view) the stick is sent
     * as a mouse wheel as before.
     */
    private void scroll(float x, float y, float u, float v, float amount) {
        float sign = amount < 0 ? -1f : 1f;
        float pixels = -sign * (float) Math.pow(Math.abs(amount), 1.5) * 22f;  // CSS pixels this frame; stick up = content down
        final float fx = x, fy = y, fa = amount;
        scrollSent++;
        web.evaluateJavascript(String.format(Locale.ROOT, "window.__qscroll?__qscroll(%.4f,%.4f,%.1f):false", u, v, pixels), value -> {
            if (!"true".equals(value)) {
                MotionEvent e = mouseEvent(MotionEvent.ACTION_SCROLL, fx, fy, 0, fa * 0.35f);
                web.dispatchGenericMotionEvent(e);
                e.recycle();
                scrollWheel++;
            }
        });
    }

    private int scrollSent, scrollWheel;  // for the status report

    private void pressKey(Panels.Key k) {
        if (k.kind == Panels.SHIFT) {
            shift = !shift;
            redrawKeyboard();
            return;
        }
        if (k.kind == Panels.CLOSE) {
            setKeyboard(false);
            return;
        }
        if (k.kind == Panels.SYMBOLS || k.kind == Panels.LETTERS) {
            panels.setPage(k.kind == Panels.SYMBOLS);
            hoverKey = -1;  // key numbers belong to the page that was showing
            shift = false;
            redrawKeyboard();
            return;
        }
        int meta = shift || k.forceShift ? KeyEvent.META_SHIFT_ON | KeyEvent.META_SHIFT_LEFT_ON : 0;
        long now = SystemClock.uptimeMillis();
        web.requestFocus();
        web.dispatchKeyEvent(new KeyEvent(now, now, KeyEvent.ACTION_DOWN, k.code, 0, meta, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0,
                InputDevice.SOURCE_KEYBOARD));
        web.dispatchKeyEvent(new KeyEvent(now, now + 30, KeyEvent.ACTION_UP, k.code, 0, meta, KeyCharacterMap.VIRTUAL_KEYBOARD, 0, 0,
                InputDevice.SOURCE_KEYBOARD));
        if (shift) {
            shift = false;
            redrawKeyboard();
        }
    }

    /** A menu button was clicked with the laser. */
    private void menuClick(int index) {
        switch (index) {
            case Panels.MENU_KEYBOARD:
                setKeyboard(!keyboardOpen);
                break;
            case Panels.MENU_SETTINGS:
                if (tutorialActive) {  // leaving the guide for the ordinary settings
                    finishTutorial();
                    setSettings(true);
                } else {
                    setSettings(!settingsOpen);
                }
                break;
            case Panels.MENU_GUIDE:
                startTutorial();
                break;
            case Panels.MENU_HOME:
                web.loadUrl(HOME);
                break;
            case Panels.MENU_RECENTER:
                nativeRecenter();
                break;
            case Panels.MENU_RELOAD:
                web.reload();
                break;
            case Panels.MENU_UPDATE:
                updateClicked();
                break;
            default:
                break;
        }
    }

    private void redrawMenu() {
        nativeSetPanel(1, Panels.WR_W, Panels.WR_H, panels.drawMenu(keyboardOpen, settingsOpen, hoverMenu, updateLabel, ballNote));
    }

    /**
     * Loads the real controller models for this headset (assets/ctl, baked by tools/bake-controllers.js): the Quest 2 ones on a
     * Quest 2, the Quest 3 ones on a Quest 3, 3S or Pro. If anything goes wrong the hands keep the plain built-in controller.
     */
    private void loadControllerModels() {
        new Thread(() -> {
            String device = android.os.Build.MODEL == null ? "" : android.os.Build.MODEL.toLowerCase(Locale.ROOT);
            String set = device.contains("quest 2") || device.equals("quest") ? "quest2" : "quest3";
            Log.i(TAG, "controllers: device \"" + device + "\" uses the " + set + " models");
            for (int hand = 0; hand < 2; hand++) {
                String name = set + (hand == 0 ? "-left" : "-right");
                try {
                    byte[] bin;
                    try (InputStream in = getAssets().open("ctl/" + name + ".bin")) {
                        bin = readAll(in);
                    }
                    ByteBuffer bb = ByteBuffer.wrap(bin).order(java.nio.ByteOrder.LITTLE_ENDIAN);
                    int count = bb.getInt();
                    float[] head = new float[72];
                    for (int i = 0; i < 72; i++) {
                        head[i] = bb.getFloat();
                    }
                    float[] verts = new float[count * 9];
                    bb.asFloatBuffer().get(verts);
                    byte[] png;
                    try (InputStream in = getAssets().open("ctl/" + name + ".tex")) {
                        png = readAll(in);
                    }
                    android.graphics.BitmapFactory.Options opts = new android.graphics.BitmapFactory.Options();
                    opts.inPreferredConfig = Bitmap.Config.ARGB_8888;
                    Bitmap tex = android.graphics.BitmapFactory.decodeByteArray(png, 0, png.length, opts);
                    if (tex == null) {
                        throw new java.io.IOException("texture did not decode");
                    }
                    if (tex.getWidth() > 1024) {
                        tex = Bitmap.createScaledBitmap(tex, 1024, 1024, true);
                    }
                    ByteBuffer px = ByteBuffer.allocateDirect(tex.getWidth() * tex.getHeight() * 4);
                    tex.copyPixelsToBuffer(px);
                    px.rewind();
                    nativeSetControllerModel(hand, verts, head, tex.getWidth(), tex.getHeight(), px);
                } catch (Exception e) {
                    Log.w(TAG, "controller model " + name + ": " + e);
                    nativeSetControllerModel(hand, null, null, 0, 0, null);
                }
            }
        }, "controller-models").start();
    }

    private void pushDisplay() {
        nativeSetDisplay(BRIGHTS[brightIdx], CONTRASTS[contrastIdx], !unobstructed);
    }

    private void setKeyboard(boolean on) {
        keyboardOpen = on;
        if (on) {
            pointerMode = true;
        }
        hoverKey = -1;
        shift = false;
        panels.setPage(false);  // always opens on the letters
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
    }

    private void setPointerMode(boolean on) {
        pointerMode = on;
        if (!on) {
            keyboardOpen = false;
            settingsOpen = tutorialActive;  // the setup guide stays up while the ball is put down
            releaseMouse();
        }
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
    }

    private void setSettings(boolean on) {
        settingsOpen = on;
        if (on) {
            pointerMode = true;  // the panel is worked with the pointer
        }
        hoverSet = -1;
        pushPanels();
        nativeSetUi(keyboardOpen, pointerMode, settingsOpen);
    }

    private void redrawKeyboard() {
        nativeSetPanel(0, Panels.KB_W, Panels.KB_H, panels.drawKeyboard(hoverKey, shift));
    }

    private void redrawSettings() {
        if (tutorialActive) {
            drawTutorialPanel();
            return;
        }
        nativeSetPanel(2, Panels.SET_W, Panels.SET_H, panels.drawSettings(settingValues(), hoverSet));
    }

    private void pushPanels() {
        redrawKeyboard();
        redrawSettings();
        redrawMenu();
    }

    // ---- updates ---------------------------------------------------------------------------------------------------

    private Updater.Info updateFound;     // set when a newer version is waiting to be installed
    private boolean updateBusy;

    private void setUpdateLabel(String label) {
        updateLabel = label;
        redrawMenu();
    }

    /** The menu's update button: the first click looks for an update, the next one (if there is one) installs it. */
    private void updateClicked() {
        if (updateBusy) {
            return;
        }
        final Updater.Info found = updateFound;
        updateBusy = true;
        setUpdateLabel(found == null ? "Checking...\n" : "Downloading\n" + found.name + "...");
        new Thread(() -> {
            String label;
            try {
                if (found == null) {
                    Updater.Info latest = Updater.fetch();
                    long mine = installedVersionCode();
                    if (latest.code > mine) {
                        updateFound = latest;
                        label = "Install update\n" + latest.name;
                    } else {
                        label = "Up to date\n(" + installedVersionName() + ")";
                    }
                } else {
                    java.io.File apk = Updater.download(this, found);
                    runOnUiThread(() -> setUpdateLabel("Installing...\n"));
                    Updater.install(this, apk);
                    label = "Confirm the\ninstall window";
                }
            } catch (Exception e) {
                Log.w(TAG, "update: " + e);
                label = "Update failed\ntry again";
            }
            final String shown = label;
            runOnUiThread(() -> {
                updateBusy = false;
                setUpdateLabel(shown);
            });
        }, "updater").start();
    }

    private long installedVersionCode() throws Exception {
        android.content.pm.PackageInfo p = getPackageManager().getPackageInfo(getPackageName(), 0);
        return p.getLongVersionCode();
    }

    private String installedVersionName() {
        try {
            return getPackageManager().getPackageInfo(getPackageName(), 0).versionName;
        } catch (Exception e) {
            return "?";
        }
    }

    private final android.content.BroadcastReceiver installStatus = new android.content.BroadcastReceiver() {
        @Override
        public void onReceive(android.content.Context context, android.content.Intent intent) {
            int code = intent.getIntExtra(android.content.pm.PackageInstaller.EXTRA_STATUS, android.content.pm.PackageInstaller.STATUS_FAILURE);
            if (code == android.content.pm.PackageInstaller.STATUS_PENDING_USER_ACTION) {
                android.content.Intent confirm = intent.getParcelableExtra(android.content.Intent.EXTRA_INTENT);
                try {
                    startActivity(confirm);  // Android's own "Do you want to update this app?" window
                    return;
                } catch (RuntimeException e) {
                    Log.w(TAG, "install window: " + e);
                }
            } else if (code == android.content.pm.PackageInstaller.STATUS_SUCCESS) {
                return;  // the app is replaced and closed by Android
            }
            Log.w(TAG, "install: " + intent.getStringExtra(android.content.pm.PackageInstaller.EXTRA_STATUS_MESSAGE));
            setUpdateLabel("Install failed\n(allow installs?)");
        }
    };

    private void registerInstallReceiver() {
        android.content.IntentFilter filter = new android.content.IntentFilter(Updater.INSTALL_STATUS);
        if (android.os.Build.VERSION.SDK_INT >= 33) {
            registerReceiver(installStatus, filter, RECEIVER_NOT_EXPORTED);
        } else {
            registerReceiver(installStatus, filter);
        }
    }

    // ---- settings ------------------------------------------------------------------------------------------------

    private static int clampIdx(int i, int n) {
        return Math.max(0, Math.min(n - 1, i));
    }

    private static int wrapIdx(int i, int n) {
        return ((i % n) + n) % n;
    }

    private AudioManager audio() {
        return (AudioManager) getSystemService(AUDIO_SERVICE);
    }

    private int volumePercent() {
        AudioManager am = audio();
        int max = Math.max(1, am.getStreamMaxVolume(AudioManager.STREAM_MUSIC));
        return Math.round(am.getStreamVolume(AudioManager.STREAM_MUSIC) * 100f / max);
    }

    private String[] settingValues() {
        return new String[] {RES_NAMES[resIdx], SHARP_NAMES[sharpIdx], UI_NAMES[uiIdx], THEME_NAMES[themeIdx],
                volumePercent() + "%", GLOW_NAMES[glowIdx], Math.round(BRIGHTS[brightIdx] * 100) + "%",
                Math.round(CONTRASTS[contrastIdx] * 100) + "%", roomName(), ROOM_LIGHT_NAMES[roomLightIdx],
                ballValue(), unobstructed ? "1" : "0"};
    }

    /** The values the page needs at the start: its layout width in CSS pixels, its pixel ratio and the theme. */
    private String pageConfig() {
        return "window.__qvrCfg=" + pageSize() + ";";
    }

    /** How big the browser itself renders: the picture's size times the sharpness (Auto limits it to about 1.8 million pixels). */
    private void computeView() {
        float scale = SHARP[sharpIdx];
        if (sharpIdx == 0) {  // Auto
            float pixels = (float) SW * SH;
            scale = pixels > AUTO_PIXELS ? (float) Math.sqrt(AUTO_PIXELS / pixels) : 1f;
        }
        VW = Math.max(640, Math.round(SW * scale));
        VH = Math.max(360, Math.round(SH * scale));
    }

    /**
     * {cssW, dpr, theme} as a JavaScript object. The page is UI_CSS_HEIGHT tall and as wide as the picture's shape says; the
     * browser shows it VH pixels tall, so one CSS pixel is VH / UI_CSS_HEIGHT pixels.
     */
    private String pageSize() {
        float cssH = UI_CSS_HEIGHT[uiIdx];
        int cssW = Math.round(cssH * SW / SH);
        float dpr = VH / cssH;
        return String.format(Locale.ROOT, "{cssW:%d,dpr:%.4f,theme:'%s'}", cssW, dpr, THEMES[themeIdx]);
    }

    private void applyPageSize() {
        String size = pageSize();
        web.evaluateJavascript("window.__qvrSet&&__qvrSet(" + size.replace(",theme:'" + THEMES[themeIdx] + "'", "") + ")", null);
    }

    /** A new picture size: resize the WebView and its SurfaceTexture, tell the VR side, and re-lay-out the page. */
    private void applyScreen() {
        SW = RES[resIdx][0];
        SH = RES[resIdx][1];
        computeView();
        web.setLayoutParams(new FrameLayout.LayoutParams(VW, VH));
        web.measure(android.view.View.MeasureSpec.makeMeasureSpec(VW, android.view.View.MeasureSpec.EXACTLY),
                android.view.View.MeasureSpec.makeMeasureSpec(VH, android.view.View.MeasureSpec.EXACTLY));
        web.layout(0, 0, VW, VH);
        if (screenTex != null) {
            screenTex.setDefaultBufferSize(SW, SH);
        }
        nativeSetScreen(SW, SH);
        applyPageSize();
    }

    /** A settings arrow or button was clicked: code is row * 2 (left) or row * 2 + 1 (right), or reload/close. */
    private void changeSetting(int code) {
        if (code == Panels.SET_RELOAD) {
            web.reload();
            return;
        }
        if (code == Panels.SET_CLOSE) {
            setSettings(false);
            return;
        }
        int row = code / 2, dir = code % 2 == 0 ? -1 : 1;
        SharedPreferences.Editor save = prefs.edit();
        switch (row) {
            case 0:
                resIdx = wrapIdx(resIdx + dir, RES.length);
                save.putInt("res", resIdx);
                applyScreen();
                break;
            case 1:
                sharpIdx = wrapIdx(sharpIdx + dir, SHARP.length);
                save.putInt("sharp", sharpIdx);
                applyScreen();
                break;
            case 2:
                uiIdx = wrapIdx(uiIdx + dir, UI_CSS_HEIGHT.length);
                save.putInt("ui", uiIdx);
                applyScreen();
                break;
            case 3:
                themeIdx = wrapIdx(themeIdx + dir, THEMES.length);
                save.putInt("theme", themeIdx);
                web.evaluateJavascript("window.__qvrSet&&__qvrSet({theme:'" + THEMES[themeIdx] + "'})", null);
                break;
            case 4: {
                AudioManager am = audio();
                int max = Math.max(1, am.getStreamMaxVolume(AudioManager.STREAM_MUSIC));
                int step = Math.max(1, Math.round(max / 10f));
                int now = am.getStreamVolume(AudioManager.STREAM_MUSIC);
                am.setStreamVolume(AudioManager.STREAM_MUSIC, Math.max(0, Math.min(max, now + dir * step)), 0);
                break;
            }
            case 5:
                glowIdx = wrapIdx(glowIdx + dir, GLOWS.length);
                save.putInt("glow", glowIdx);
                nativeSetLook(GLOWS[glowIdx]);
                break;
            case 6:
                brightIdx = clampIdx(brightIdx + dir, BRIGHTS.length);
                save.putInt("bright", brightIdx);
                pushDisplay();
                break;
            case 7:
                contrastIdx = clampIdx(contrastIdx + dir, CONTRASTS.length);
                save.putInt("contrast", contrastIdx);
                pushDisplay();
                break;
            case 8:
                roomIdx = wrapIdx(roomIdx + dir, Rooms.count() + 3);
                save.putInt("room", roomIdx);
                updateRoom();
                break;
            case 9:
                roomLightIdx = wrapIdx(roomLightIdx + dir, ROOM_LIGHTS.length);
                save.putInt("roomlight", roomLightIdx);
                updateRoom();
                break;
            case 10: {
                int n = Math.max(1, ballsUnlocked());
                ballIdx = Math.floorMod(ballIdx + dir, n);
                save.putInt("ball", ballIdx);
                nativeSetBall(ballIdx);
                ballNote = null;
                redrawMenu();
                break;
            }
            default:
                unobstructed = !unobstructed;
                save.putBoolean("unobstructed", unobstructed);
                pushDisplay();
                break;
        }
        save.apply();
        redrawSettings();
    }

    // ---- lifecycle ----------------------------------------------------------------------------------------------

    @Override
    protected void onPause() {
        super.onPause();
        if (resumedAt > 0) {
            playMs = totalPlayMs();
            resumedAt = 0;
            prefs.edit().putLong("playMs", playMs).apply();
        }
        CookieManager.getInstance().flush();
        web.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumedAt = SystemClock.elapsedRealtime();
        web.onResume();
    }

    @Override
    protected void onDestroy() {
        running = false;
        CookieManager.getInstance().flush();
        nativeStop();
        super.onDestroy();
        Process.killProcess(Process.myPid());
    }
}


// PokeBonk VR: the OpenXR side. Runs on its own thread.
//  - copies the WebView's picture (a SurfaceTexture) onto a curved screen (a cylinder layer),
//  - reads the Touch controllers and gives them to Java every frame (Java turns them into a gamepad, a mouse or keys),
//  - shows the little keyboard and the wrist panel (quad layers; their pictures are drawn by Java),
//  - draws a dark room: a floor grid, the controllers, a pointer ray and a glow around the screen in the screen's colours.
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <android/log.h>
#include <jni.h>
#include <math.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

// The screen's swapchain is made once at the largest size; the shown picture uses the top-left g_sw x g_sh part of it,
// so changing the resolution (from the settings panel) costs nothing.
#define SCREEN_MAX_W 3840
#define SCREEN_MAX_H 1620
#define KB_W 1000
#define KB_H 360
#define WR_W 600     // the menu panel (it used to be on the wrist; it now floats on the right)
#define WR_H 660
#define SET_W 720
#define SET_H 1062

// where things are, in metres
#define SCR_RADIUS 3.0f      // the screen is a slice of a cylinder around the viewer, so this is also its distance
#define SCR_HEIGHT 2.025f    // the screen is always this tall; wider pictures make it wider (and more curved)
#define KB_WIDTH 0.70f
#define WR_SIZE_W 0.55f      // the menu panel
#define WR_SIZE_H (WR_SIZE_W * WR_H / WR_W)
#define SET_WIDTH 0.85f
// the two things on the player's right: reach a hand into one to use it (nothing to press)
#define ZONE_R 0.10f

static volatile int g_sw = 1600, g_sh = 900;  // the picture's size in pixels (set from Java)
static volatile int g_geom_dirty = 1;         // the glow sheet must be rebuilt for a new shape
static volatile float g_glow_gain = 1.0f;
static volatile float g_bright = 1.0f, g_contrast = 1.0f;  // the screen's brightness and contrast (set from Java)
static volatile int g_hands_over;                          // 1: hands and laser are drawn over the screen too
static int g_set_user, g_wr_user;      // the player dragged the settings / menu panel somewhere: leave it there (until Recenter)
static int g_base_gen;                 // counts placements, so things that follow the player can start fresh
static volatile int g_tut;             // the setup guide is showing: the settings panel sits right in front of the player
static volatile int g_tut_changed;
static volatile int g_recenter_req;
static float g_scr_w = 3.6f, g_scr_angle = 1.2f;  // the screen's width in metres and the angle it covers
#define SCR_WIDTH g_scr_w
#define SCR_ANGLE g_scr_angle

// the room around the screen (see ROOM_FS): its pictures arrive from Java, are copied here, and are uploaded by the VR thread
#define ROOM_SLOTS 5  // ground, path, far mountains, near mountains, and the sprite sheet of props
#define PROP_MAX 48   // sprites in the sheet
#define PROP_COUNT 100  // props scattered in the room
static float g_prop_rect[PROP_MAX * 4], g_prop_fr[PROP_MAX];
static int g_prop_kr[10];                // for each kind (0 tall, 1 small, 2 landmark, 3 item, 4 pokemon): first sprite, count
static int g_prop_atlas_w = 1, g_prop_atlas_h = 1;
static volatile int g_room_lobby;        // the main-menu look: a glowing grid floor, items floating high up
// landmark models (up to three), as plain triangles: x y z, normal, colour per corner
#define MODEL_MAX_VERTS 40000
#define MODEL_MAX 3
static float *g_model_pend;
static int g_model_pend_n, g_model_pend_count, g_model_pend_dirty;
static int g_model_ranges[MODEL_MAX * 2], g_model_count;
static float g_model_place[MODEL_MAX * 3];
static unsigned int g_model_vbo, g_model_vao;
static pthread_mutex_t g_room_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char *g_room_pend[ROOM_SLOTS];
static int g_room_pw[ROOM_SLOTS], g_room_ph[ROOM_SLOTS], g_room_pdirty[ROOM_SLOTS];
static unsigned int g_room_tex[ROOM_SLOTS];
static float g_room_has[ROOM_SLOTS];
// the Quest controller models (baked by tools/bake-controllers.js), one per hand; Java picks Quest 2 or Quest 3 ones
typedef struct {
    float *verts;                  // 9 floats per corner: position, normal, uv, part (0 body, 1 thumbstick, 2 buttons)
    int count;
    float head[72];                // plate centre xyz, plate radius, thumbstick centre xyz, unused, plate normal xyz, unused, then how the moving parts move
    unsigned char *tex;            // RGBA
    int tw, th, dirty;
    unsigned int vao, vbo, texid;  // used by the VR thread only
    int ready;
} ctlmodel_t;
static ctlmodel_t g_cmod[2];
static volatile int g_room_on;
static float g_room_col[9] = {0.02f, 0.02f, 0.06f, 0.10f, 0.10f, 0.22f, 0.06f, 0.06f, 0.14f};
static volatile float g_room_amb = 0.6f;

static void vlog(const char *fmt, ...) {
    char text[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    __android_log_print(ANDROID_LOG_INFO, "pokebonkvr", "[xr] %s", text);
}

// ---- small maths -----------------------------------------------------------------------------------------------

typedef struct { float x, y, z; } v3;
typedef struct { float m[16]; } mat4;  // column-major, m[col * 4 + row]

static v3 v3make(float x, float y, float z) { v3 v = {x, y, z}; return v; }
static v3 v3add(v3 a, v3 b) { return v3make(a.x + b.x, a.y + b.y, a.z + b.z); }
static v3 v3sub(v3 a, v3 b) { return v3make(a.x - b.x, a.y - b.y, a.z - b.z); }
static v3 v3mul(v3 a, float s) { return v3make(a.x * s, a.y * s, a.z * s); }
static float v3dot(v3 a, v3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static v3 v3cross(v3 a, v3 b) {
    return v3make(a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x);
}
static v3 v3norm(v3 a) {
    float l = sqrtf(v3dot(a, a));
    return l > 1e-6f ? v3mul(a, 1.0f / l) : v3make(0, 0, -1);
}

static mat4 m4_mul(mat4 a, mat4 b) {
    mat4 r;
    for (int c = 0; c < 4; c++)
        for (int row = 0; row < 4; row++) {
            float s = 0;
            for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
            r.m[c * 4 + row] = s;
        }
    return r;
}

static mat4 m4_basis(v3 o, v3 x, v3 y, v3 z) {
    mat4 m;
    memset(&m, 0, sizeof m);
    m.m[0] = x.x; m.m[1] = x.y; m.m[2] = x.z;
    m.m[4] = y.x; m.m[5] = y.y; m.m[6] = y.z;
    m.m[8] = z.x; m.m[9] = z.y; m.m[10] = z.z;
    m.m[12] = o.x; m.m[13] = o.y; m.m[14] = o.z;
    m.m[15] = 1;
    return m;
}

static void quat_rows(XrQuaternionf q, float r[9]) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    r[0] = 1 - 2 * (y * y + z * z); r[1] = 2 * (x * y - z * w);     r[2] = 2 * (x * z + y * w);
    r[3] = 2 * (x * y + z * w);     r[4] = 1 - 2 * (x * x + z * z); r[5] = 2 * (y * z - x * w);
    r[6] = 2 * (x * z - y * w);     r[7] = 2 * (y * z + x * w);     r[8] = 1 - 2 * (x * x + y * y);
}

static v3 quat_rotate(XrQuaternionf q, v3 v) {
    float r[9];
    quat_rows(q, r);
    return v3make(r[0] * v.x + r[1] * v.y + r[2] * v.z, r[3] * v.x + r[4] * v.y + r[5] * v.z,
                  r[6] * v.x + r[7] * v.y + r[8] * v.z);
}

// rotation whose columns are the given axes
static XrQuaternionf quat_from_basis(v3 x, v3 y, v3 z) {
    float m00 = x.x, m01 = y.x, m02 = z.x, m10 = x.y, m11 = y.y, m12 = z.y, m20 = x.z, m21 = y.z, m22 = z.z;
    float tr = m00 + m11 + m22;
    XrQuaternionf q;
    if (tr > 0) {
        float s = sqrtf(tr + 1) * 2;
        q.w = 0.25f * s; q.x = (m21 - m12) / s; q.y = (m02 - m20) / s; q.z = (m10 - m01) / s;
    } else if (m00 > m11 && m00 > m22) {
        float s = sqrtf(1 + m00 - m11 - m22) * 2;
        q.w = (m21 - m12) / s; q.x = 0.25f * s; q.y = (m01 + m10) / s; q.z = (m02 + m20) / s;
    } else if (m11 > m22) {
        float s = sqrtf(1 + m11 - m00 - m22) * 2;
        q.w = (m02 - m20) / s; q.x = (m01 + m10) / s; q.y = 0.25f * s; q.z = (m12 + m21) / s;
    } else {
        float s = sqrtf(1 + m22 - m00 - m11) * 2;
        q.w = (m10 - m01) / s; q.x = (m02 + m20) / s; q.y = (m12 + m21) / s; q.z = 0.25f * s;
    }
    return q;
}

static XrQuaternionf quat_yaw(float yaw) {
    XrQuaternionf q = {0, sinf(yaw * 0.5f), 0, cosf(yaw * 0.5f)};
    return q;
}

static mat4 m4_view(XrPosef p) {
    float r[9];
    quat_rows(p.orientation, r);
    mat4 m;
    memset(&m, 0, sizeof m);
    for (int row = 0; row < 3; row++)
        for (int col = 0; col < 3; col++) m.m[col * 4 + row] = r[col * 3 + row];  // R transposed
    v3 t = v3make(p.position.x, p.position.y, p.position.z);
    m.m[12] = -(m.m[0] * t.x + m.m[4] * t.y + m.m[8] * t.z);
    m.m[13] = -(m.m[1] * t.x + m.m[5] * t.y + m.m[9] * t.z);
    m.m[14] = -(m.m[2] * t.x + m.m[6] * t.y + m.m[10] * t.z);
    m.m[15] = 1;
    return m;
}

static mat4 m4_proj(XrFovf fov, float n, float f) {
    float l = tanf(fov.angleLeft), rr = tanf(fov.angleRight), u = tanf(fov.angleUp), d = tanf(fov.angleDown);
    float w = rr - l, h = u - d;
    mat4 m;
    memset(&m, 0, sizeof m);
    m.m[0] = 2 / w;
    m.m[5] = 2 / h;
    m.m[8] = (rr + l) / w;
    m.m[9] = (u + d) / h;
    m.m[10] = -(f + n) / (f - n);
    m.m[11] = -1;
    m.m[14] = -2 * f * n / (f - n);
    return m;
}

// ---- Java glue -------------------------------------------------------------------------------------------------

static JavaVM *g_vm;
static jclass g_cls;
static JNIEnv *g_env;  // the VR thread's own
static jmethodID m_create, m_input, m_exit, m_update, m_stamp, m_matrix;
static jobject g_st;           // the SurfaceTexture
static jfloatArray g_in_arr, g_mat_arr;
static volatile int g_quit;
static volatile int g_ui_kb, g_ui_pointer, g_ui_set;  // set by Java
static pthread_t g_thread;

// panels drawn by Java (0 keyboard, 1 wrist, 2 settings), already flipped for OpenGL
static pthread_mutex_t g_panel_lock = PTHREAD_MUTEX_INITIALIZER;
static unsigned char g_panel_px0[KB_W * KB_H * 4], g_panel_px1[WR_W * WR_H * 4], g_panel_px2[SET_W * SET_H * 4];
static int g_panel_dirty[3];

JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetPanel(JNIEnv *env, jclass cls, jint id, jint w, jint h,
                                                                       jobject buf) {
    if (id < 0 || id > 2) return;
    int want_w = id == 0 ? KB_W : id == 1 ? WR_W : SET_W, want_h = id == 0 ? KB_H : id == 1 ? WR_H : SET_H;
    if (w != want_w || h != want_h) return;
    const unsigned char *src = (*env)->GetDirectBufferAddress(env, buf);
    if (!src) return;
    unsigned char *dst = id == 0 ? g_panel_px0 : id == 1 ? g_panel_px1 : g_panel_px2;
    pthread_mutex_lock(&g_panel_lock);
    for (int y = 0; y < h; y++) memcpy(dst + (size_t) (h - 1 - y) * w * 4, src + (size_t) y * w * 4, (size_t) w * 4);
    g_panel_dirty[id] = 1;
    pthread_mutex_unlock(&g_panel_lock);
}

JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetUi(JNIEnv *env, jclass cls, jboolean kb, jboolean pointer,
                                                                    jboolean settings) {
    g_ui_kb = kb;
    g_ui_pointer = pointer;
    g_ui_set = settings;
}

/** The size of the picture the WebView draws (pixels). The screen gets wider for wider pictures. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetScreen(JNIEnv *env, jclass cls, jint w, jint h) {
    if (w < 640) w = 640;
    if (h < 360) h = 360;
    if (w > SCREEN_MAX_W) w = SCREEN_MAX_W;
    if (h > SCREEN_MAX_H) h = SCREEN_MAX_H;
    g_scr_w = SCR_HEIGHT * (float) w / (float) h;
    g_scr_angle = g_scr_w / SCR_RADIUS;
    g_sw = w;
    g_sh = h;
    g_geom_dirty = 1;
}

/** The screen's brightness and contrast (1 is as the game draws it), and whether hands show over the screen. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetDisplay(JNIEnv *env, jclass cls, jfloat bright, jfloat contrast,
                                                                           jboolean handsOver) {
    g_bright = bright < 0.2f ? 0.2f : bright > 2.0f ? 2.0f : bright;
    g_contrast = contrast < 0.3f ? 0.3f : contrast > 2.0f ? 2.0f : contrast;
    g_hands_over = handsOver ? 1 : 0;
}

/** The setup guide is showing (it sits in front of the player instead of off to the side). */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetTutorial(JNIEnv *env, jclass cls, jboolean on) {
    g_tut = on ? 1 : 0;
    g_tut_changed = 1;
}

/** Puts the screen, menu and stations in front of the player again. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeRecenter(JNIEnv *env, jclass cls) {
    g_recenter_req = 1;
}

/** How bright the glow around the screen is (0 turns it off). */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetLook(JNIEnv *env, jclass cls, jfloat glow) {
    g_glow_gain = glow;
}

/** One of the room's pictures (0 ground, 1 path, 2 far mountains, 3 near mountains); width 0 removes it. Rows run top to bottom. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetRoom(JNIEnv *env, jclass cls, jint slot, jint w, jint h,
                                                                        jobject buf) {
    if (slot < 0 || slot >= ROOM_SLOTS) return;
    unsigned char *copy = NULL;
    if (w > 0 && h > 0 && buf) {
        void *p = (*env)->GetDirectBufferAddress(env, buf);
        jlong cap = (*env)->GetDirectBufferCapacity(env, buf);
        size_t need = (size_t) w * (size_t) h * 4;
        if (p && cap >= (jlong) need) {
            copy = malloc(need);
            if (copy) memcpy(copy, p, need);
        }
    }
    if (!copy) { w = 0; h = 0; }
    pthread_mutex_lock(&g_room_lock);
    free(g_room_pend[slot]);
    g_room_pend[slot] = copy;
    g_room_pw[slot] = w;
    g_room_ph[slot] = h;
    g_room_pdirty[slot] = 1;
    pthread_mutex_unlock(&g_room_lock);
}

/** A hand's controller model from Java: baked corners (9 floats each), the plate/thumbstick numbers, and its texture (RGBA).
 *  An empty call removes it, and the hand goes back to the plain built-in controller. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetControllerModel(JNIEnv *env, jclass cls, jint hand, jfloatArray verts,
                                                                                   jfloatArray head, jint w, jint h, jobject tex) {
    if (hand < 0 || hand > 1) return;
    float *v = NULL;
    unsigned char *t = NULL;
    float hd[72] = {0};
    int n = 0;
    if (verts && head && tex && w > 0 && h > 0) {
        n = (*env)->GetArrayLength(env, verts) / 9;
        void *p = (*env)->GetDirectBufferAddress(env, tex);
        jlong cap = (*env)->GetDirectBufferCapacity(env, tex);
        size_t need = (size_t) w * (size_t) h * 4;
        if (n > 0 && n < 60000 && p && cap >= (jlong) need) {
            v = malloc((size_t) n * 9 * sizeof(float));
            t = malloc(need);
            if (v && t) {
                (*env)->GetFloatArrayRegion(env, verts, 0, n * 9, v);
                (*env)->GetFloatArrayRegion(env, head, 0, 72, hd);
                memcpy(t, p, need);
            } else {
                free(v);
                free(t);
                v = NULL;
                t = NULL;
            }
        }
    }
    pthread_mutex_lock(&g_room_lock);
    free(g_cmod[hand].verts);
    free(g_cmod[hand].tex);
    g_cmod[hand].verts = v;
    g_cmod[hand].tex = t;
    g_cmod[hand].count = v ? n : 0;
    g_cmod[hand].tw = w;
    g_cmod[hand].th = h;
    memcpy(g_cmod[hand].head, hd, sizeof hd);
    g_cmod[hand].dirty = 1;
    pthread_mutex_unlock(&g_room_lock);
}

/** Where each sprite is on the props sheet: x, y, width, height of its first frame, frame count, and the five kinds' ranges. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetSprites(JNIEnv *env, jclass cls, jfloatArray rects,
                                                                           jfloatArray frames, jintArray ranges, jint atlasW,
                                                                           jint atlasH) {
    int n = rects ? (*env)->GetArrayLength(env, rects) / 4 : 0;
    if (n > PROP_MAX) n = PROP_MAX;
    float r[PROP_MAX * 4] = {0}, f[PROP_MAX] = {0};
    int k[10] = {0};
    if (n > 0) {
        (*env)->GetFloatArrayRegion(env, rects, 0, n * 4, r);
        (*env)->GetFloatArrayRegion(env, frames, 0, n, f);
        (*env)->GetIntArrayRegion(env, ranges, 0, 10, k);
    }
    pthread_mutex_lock(&g_room_lock);
    memcpy(g_prop_rect, r, sizeof r);
    memcpy(g_prop_fr, f, sizeof f);
    memcpy(g_prop_kr, k, sizeof k);
    g_prop_atlas_w = atlasW > 0 ? atlasW : 1;
    g_prop_atlas_h = atlasH > 0 ? atlasH : 1;
    pthread_mutex_unlock(&g_room_lock);
}

/** The room's landmark models: triangles (nine numbers per corner), each model's range of corners, and where it stands. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetModels(JNIEnv *env, jclass cls, jfloatArray verts,
                                                                          jintArray ranges, jfloatArray place, jint count) {
    float *copy = NULL;
    int n = 0, cnt = 0;
    int r[MODEL_MAX * 2] = {0};
    float pl[MODEL_MAX * 3] = {0};
    if (verts && ranges && place && count > 0 && count <= MODEL_MAX) {
        n = (*env)->GetArrayLength(env, verts) / 9;
        if (n > 0 && n <= MODEL_MAX_VERTS) {
            copy = malloc((size_t) n * 9 * sizeof(float));
            if (copy) {
                (*env)->GetFloatArrayRegion(env, verts, 0, n * 9, copy);
                (*env)->GetIntArrayRegion(env, ranges, 0, count * 2, r);
                (*env)->GetFloatArrayRegion(env, place, 0, count * 3, pl);
                cnt = count;
            }
        }
    }
    pthread_mutex_lock(&g_room_lock);
    free(g_model_pend);
    g_model_pend = copy;
    g_model_pend_n = copy ? n : 0;
    g_model_pend_count = cnt;
    memcpy(g_model_ranges, r, sizeof r);
    memcpy(g_model_place, pl, sizeof pl);
    g_model_pend_dirty = 1;
    pthread_mutex_unlock(&g_room_lock);
}

/** The room's colours (sky top, sky at the horizon, plain floor: nine numbers), how bright it is, whether it is shown, and the menu look. */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetRoomTheme(JNIEnv *env, jclass cls, jfloatArray colours,
                                                                             jfloat light, jboolean on, jboolean lobby) {
    g_room_lobby = lobby ? 1 : 0;
    if (colours && (*env)->GetArrayLength(env, colours) >= 9) {
        float c[9];
        (*env)->GetFloatArrayRegion(env, colours, 0, 9, c);
        memcpy(g_room_col, c, sizeof c);
    }
    g_room_amb = light;
    g_room_on = on ? 1 : 0;
}

// ---- EGL and OpenGL -------------------------------------------------------------------------------------------

static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static EGLConfig g_cfg;
static EGLContext g_ctx = EGL_NO_CONTEXT;

static int egl_setup(void) {
    g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g_dpy == EGL_NO_DISPLAY || !eglInitialize(g_dpy, NULL, NULL)) {
        vlog("eglInitialize failed");
        return 0;
    }
    eglBindAPI(EGL_OPENGL_ES_API);
    const EGLint attribs[] = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
                              EGL_DEPTH_SIZE, 24, EGL_STENCIL_SIZE, 8,
                              EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT,
                              EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_NONE};
    EGLint count = 0;
    if (!eglChooseConfig(g_dpy, attribs, &g_cfg, 1, &count) || count == 0) {
        vlog("no EGL config with OpenGL ES 3");
        return 0;
    }
    const EGLint ctx_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    g_ctx = eglCreateContext(g_dpy, g_cfg, EGL_NO_CONTEXT, ctx_attribs);
    if (g_ctx == EGL_NO_CONTEXT) {
        vlog("eglCreateContext failed: 0x%x", eglGetError());
        return 0;
    }
    const EGLint pb[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    EGLSurface surface = eglCreatePbufferSurface(g_dpy, g_cfg, pb);
    if (surface == EGL_NO_SURFACE || !eglMakeCurrent(g_dpy, surface, surface, g_ctx)) {
        vlog("could not make the context current: 0x%x", eglGetError());
        return 0;
    }
    vlog("EGL ready: %s / %s", (const char *) glGetString(GL_RENDERER), (const char *) glGetString(GL_VERSION));
    return 1;
}

static GLuint compile(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        vlog("shader compile error: %s", log);
    }
    return s;
}

static GLuint program(const char *vs, const char *fs) {
    GLuint p = glCreateProgram();
    glAttachShader(p, compile(GL_VERTEX_SHADER, vs));
    glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs));
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof log, NULL, log);
        vlog("shader link error: %s", log);
    }
    return p;
}

// plain coloured shapes (floor, controllers, ray)
static const char *FLAT_VS =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos;\n"
    "uniform mat4 uMVP;\n"
    "void main() { gl_Position = uMVP * vec4(aPos, 1.0); }\n";
static const char *FLAT_FS =
    "#version 300 es\n"
    "precision mediump float;\n"
    "uniform vec4 uColor; uniform float uSrgb;\n"
    "out vec4 o;\n"
    "void main() { vec3 c = uColor.rgb; if (uSrgb > 0.5) c = pow(c, vec3(2.2)); o = vec4(c, uColor.a); }\n";

// the WebView's picture onto the screen's swapchain image, with the pointer dot
static const char *BLIT_VS =
    "#version 300 es\n"
    "out vec2 vUv;\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  vUv = p; gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";
static const char *BLIT_FS =
    "#version 300 es\n"
    "#extension GL_OES_EGL_image_external_essl3 : require\n"
    "precision highp float;\n"
    "uniform samplerExternalOES uTex; uniform mat4 uST; uniform vec4 uCursor; uniform float uSrgb; uniform float uAspect;\n"
    "uniform vec2 uBC;\n"  // brightness, contrast
    "in vec2 vUv; out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = texture(uTex, (uST * vec4(vUv, 0.0, 1.0)).xy).rgb;\n"
    "  c = clamp(((c - 0.5) * uBC.y + 0.5) * uBC.x, 0.0, 1.0);\n"
    "  if (uCursor.w > 0.5) {\n"
    "    float r = length((vUv - uCursor.xy) * vec2(uAspect, 1.0));\n"
    "    if (r < uCursor.z) c = vec3(1.0);\n"
    "    if (r < uCursor.z * 0.72) c = vec3(0.95, 0.10, 0.12);\n"
    "    if (r < uCursor.z * 0.3) c = vec3(1.0);\n"
    "  }\n"
    "  if (uSrgb > 0.5) c = pow(c, vec3(2.2));\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

// the glow: a bigger curved sheet behind the screen; each point takes the colour of the nearest part of the picture
static const char *GLOW_VS =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec2 aST;\n"
    "uniform mat4 uMVP; out vec2 vST;\n"
    "void main() { vST = aST; gl_Position = uMVP * vec4(aPos, 1.0); }\n";
static const char *GLOW_FS =
    "#version 300 es\n"
    "#extension GL_OES_EGL_image_external_essl3 : require\n"
    "precision highp float;\n"
    "uniform sampler2D uSmall; uniform vec2 uHalf; uniform float uGain; uniform float uSrgb; uniform float uMargin;\n"
    "in vec2 vST; out vec4 o;\n"
    "void main() {\n"
    "  vec2 ex = max(abs(vST) - uHalf, vec2(0.0));\n"
    "  float dist = length(ex);\n"
    "  vec2 c = clamp(vST / (uHalf * 2.0) + 0.5, 0.0, 1.0);\n"
    "  vec2 toC = vec2(0.5) - c;\n"
    "  vec3 col = texture(uSmall, c).rgb * 0.5 + texture(uSmall, c + toC * 0.08).rgb * 0.3\n"
    "           + texture(uSmall, c + toC * 0.2).rgb * 0.2;\n"
    "  // fades smoothly to exactly nothing at the sheet's edge, so there is no visible frame\n"
    "  float fall = 1.0 - smoothstep(0.0, 1.0, clamp(dist / uMargin, 0.0, 1.0));\n"
    "  vec3 g = col * exp(-dist * 2.2) * fall * fall * uGain;\n"
    "  // a trace of noise so the long dark gradient cannot show steps\n"
    "  float nz = fract(sin(dot(gl_FragCoord.xy, vec2(12.9898, 78.233))) * 43758.5453) - 0.5;\n"
    "  g = max(g + vec3(nz / 255.0) * smoothstep(0.0, 0.02, max(g.r, max(g.g, g.b))), vec3(0.0));\n"
    "  if (uSrgb > 0.5) g = pow(g, vec3(2.2));\n"
    "  o = vec4(g, 1.0);\n"
    "}\n";

// a small blurred copy of the picture for the glow: every output pixel is the average of 36 samples of the cell it
// covers, and it eases toward each new frame (mix) instead of jumping, so the glow neither sparkles nor flickers
static const char *AVG_FS =
    "#version 300 es\n"
    "#extension GL_OES_EGL_image_external_essl3 : require\n"
    "precision highp float;\n"
    "uniform samplerExternalOES uTex; uniform sampler2D uPrev; uniform mat4 uST; uniform vec2 uCell; uniform float uMix;\n"
    "in vec2 vUv; out vec4 o;\n"
    "void main() {\n"
    "  vec3 sum = vec3(0.0);\n"
    "  for (int j = 0; j < 6; j++) {\n"
    "    for (int i = 0; i < 6; i++) {\n"
    "      vec2 p = vUv + ((vec2(float(i), float(j)) + 0.5) / 6.0 - 0.5) * uCell;\n"
    "      sum += texture(uTex, (uST * vec4(p, 0.0, 1.0)).xy).rgb;\n"
    "    }\n"
    "  }\n"
    "  o = vec4(mix(texture(uPrev, vUv).rgb, sum / 36.0, uMix), 1.0);\n"
    "}\n";

// The room: one full-screen pass per eye that works out, for each pixel, what the eye sees in that direction: a sky with a
// few stars, two rings of the zone's mountain pictures, and a floor of the zone's ground and path tiles, lit by the colours
// the screen is showing. Nothing is built from triangles, so it costs one cheap pass.
static const char *ROOM_VS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 uTan; uniform mat3 uRot; uniform sampler2D uSmall;\n"
    "out vec3 vDir; out vec3 vL; out vec3 vM; out vec3 vR;\n"
    "vec3 band(float x) {\n"
    "  vec3 s = vec3(0.0);\n"
    "  for (int j = 0; j < 3; j++) s += textureLod(uSmall, vec2(x, 0.2 + 0.3 * float(j)), 0.0).rgb;\n"
    "  return s / 3.0;\n"
    "}\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "  vDir = uRot * vec3(mix(uTan.x, uTan.y, p.x), mix(uTan.z, uTan.w, p.y), -1.0);\n"
    "  vL = band(0.17); vM = band(0.5); vR = band(0.83);\n"
    "}\n";
static const char *ROOM_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uCam; uniform float uFloorY; uniform vec3 uTop; uniform vec3 uHor; uniform vec3 uFloorCol;\n"
    "uniform float uAmb; uniform float uSrgb; uniform vec4 uHas; uniform float uGrid;\n"
    "uniform vec3 uOrg; uniform vec3 uAx; uniform vec3 uAz; uniform vec3 uLight; uniform float uTurn;\n"
    "uniform sampler2D uGround; uniform sampler2D uPath; uniform sampler2D uFar; uniform sampler2D uNear;\n"
    "in vec3 vDir; in vec3 vL; in vec3 vM; in vec3 vR; out vec4 o;\n"
    "float hash(vec3 p) { return fract(sin(dot(p, vec3(12.9898, 78.233, 37.719))) * 43758.5453); }\n"
    "vec3 screenLight(vec3 P) {\n"
    "  float s = clamp(dot(P - uOrg, uAx) * 0.12 + 0.5, 0.0, 1.0);\n"
    "  return s < 0.5 ? mix(vL, vM, s * 2.0) : mix(vM, vR, s * 2.0 - 1.0);\n"
    "}\n"
    "vec4 ring(sampler2D tx, vec3 d, float R, float base) {\n"
    "  float h = length(d.xz);\n"
    "  if (h < 0.0001) return vec4(0.0);\n"
    "  float t = R / h;\n"
    "  float y = uCam.y - uFloorY + t * d.y;\n"
    "  ivec2 sz = textureSize(tx, 0);\n"
    "  float H = 6.2831853 * R * float(sz.y) / float(sz.x);\n"
    "  float v = y / H + base;\n"
    "  if (y < 0.0 || v > 1.0) return vec4(0.0);\n"
    "  float u = atan(d.x, d.z) / 6.2831853 + 0.5 + uTurn;\n"
    "  return texture(tx, vec2(u, 1.0 - v));\n"
    "}\n"
    "void main() {\n"
    "  vec3 d = normalize(vDir);\n"
    "  float sc = 0.4 + 0.9 * uAmb;\n"
    "  vec3 horC = uHor * sc;\n"
    "  vec3 tint = uHor / max(max(uHor.r, max(uHor.g, uHor.b)), 0.05);\n"
    "  vec3 amb3 = uAmb * mix(vec3(1.0), tint, 0.6);\n"
    "  vec3 mid = (vL + vM + vR) / 3.0;\n"
    "  vec3 col = mix(uHor, uTop, pow(clamp(d.y, 0.0, 1.0), 0.55)) * sc;\n"
    "  if (d.y > 0.08) {\n"
    "    float hs = hash(floor(d * 220.0));\n"
    "    float k = max((hs - 0.9988) / 0.0012, 0.0);\n"
    "    col += vec3(0.8, 0.85, 1.0) * k * 0.9 * smoothstep(0.08, 0.35, d.y) * max(1.25 - uAmb, 0.0);\n"
    "  }\n"
    "  if (d.y < -0.0004) {\n"
    "    float t = (uFloorY - uCam.y) / d.y;\n"
    "    vec3 P = uCam + d * t;\n"
    "    float hd = t * length(d.xz);\n"
    "    float lx = dot(P - uOrg, uAx);\n"
    "    float lz = dot(P - uOrg, uAz);\n"
    "    vec2 uv = vec2(lx, lz) / 1.3;\n"
    "    vec3 g = mix(uFloorCol, texture(uGround, uv).rgb, uHas.x);\n"
    "    vec3 pth = texture(uPath, uv).rgb;\n"
    "    float edge = abs(lx) - (0.95 + 0.1 * sin(lz * 1.9));\n"
    "    float onPath = step(edge, 0.0) * uHas.y;\n"
    "    vec3 alb = mix(g, pth, onPath);\n"
    "    alb *= 1.0 - 0.4 * (1.0 - smoothstep(0.0, 0.05, abs(edge))) * uHas.y;\n"
    "    vec3 Lv = uLight - P;\n"
    "    float dist2 = dot(Lv, Lv);\n"
    "    float lam = 0.35 + 0.65 * max(Lv.y * inversesqrt(dist2), 0.0);\n"
    "    vec3 lit = amb3 + screenLight(P) * (1.7 * lam / (1.0 + dist2 * 0.06));\n"
    "    if (uGrid > 0.5) {\n"
    "      // the menu room: a dark floor with a grid that glows in the colours of the screen\n"
    "      vec2 gp = vec2(lx, lz) / 0.5;\n"
    "      vec2 gd = abs(fract(gp - 0.5) - 0.5) / max(fwidth(gp), vec2(0.0001));\n"
    "      float ln = 1.0 - min(min(gd.x, gd.y), 1.0);\n"
    "      vec2 g2 = vec2(lx, lz) / 4.0;\n"
    "      vec2 gd2 = abs(fract(g2 - 0.5) - 0.5) / max(fwidth(g2), vec2(0.0001));\n"
    "      float ln2 = 1.0 - min(min(gd2.x, gd2.y), 1.0);\n"
    "      vec3 sl = screenLight(P);\n"
    "      vec3 gridCol = (vec3(0.10, 0.14, 0.42) * (0.6 + 0.8 * uAmb) + sl * 1.5 / (1.0 + dist2 * 0.03)) * (ln * 0.8 + ln2 * 0.7);\n"
    "      vec3 base = uFloorCol * (amb3 + sl * (0.9 / (1.0 + dist2 * 0.06)));\n"
    "      col = mix(base + gridCol, horC, 1.0 - exp(-hd * 0.045));\n"
    "    } else {\n"
    "      col = mix(alb * lit, horC, 1.0 - exp(-hd * 0.055));\n"
    "    }\n"
    "  }\n"
    "  if (uHas.z > 0.5) {\n"
    "    vec4 r = ring(uFar, d, 70.0, 0.235);\n"
    "    vec3 c = mix(r.rgb * (amb3 * 0.9 + mid * 0.3), horC * r.a, 0.55);\n"
    "    col = col * (1.0 - r.a) + c;\n"
    "  }\n"
    "  if (uHas.w > 0.5) {\n"
    "    vec4 r = ring(uNear, d, 44.0, 0.235);\n"
    "    vec3 c = mix(r.rgb * (amb3 * 0.95 + mid * 0.35), horC * r.a, 0.25);\n"
    "    col = col * (1.0 - r.a) + c;\n"
    "  }\n"
    "  col += (hash(vec3(gl_FragCoord.xy, 1.0)) - 0.5) / 255.0;\n"
    "  if (uSrgb > 0.5) col = pow(max(col, vec3(0.0)), vec3(2.2));\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

// The props: trees, bushes, landmarks, items and pokemon, as upright pictures that turn to face you. Where each one stands,
// which sprite it is and how big, is worked out from its number alone, so nothing is sent from the app but the sprite sheet.
static const char *PROP_VS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform mat4 uVP; uniform vec3 uCam; uniform float uFloorY; uniform vec3 uHor; uniform float uAmb; uniform float uTime;\n"
    "uniform float uLift; uniform vec3 uOrg; uniform vec3 uAx; uniform vec3 uAz; uniform sampler2D uSmall;\n"
    "uniform vec4 uRect[48]; uniform float uFr[48]; uniform ivec2 uKr[5]; uniform vec2 uAtlasSize;\n"
    "out vec2 vUv; out vec3 vLight; out float vFog; out float vGlow;\n"
    "float h1(float n) { return fract(sin(n * 12.9898 + 4.1414) * 43758.5453); }\n"
    "vec3 band(float x) {\n"
    "  vec3 s = vec3(0.0);\n"
    "  for (int j = 0; j < 3; j++) s += textureLod(uSmall, vec2(x, 0.2 + 0.3 * float(j)), 0.0).rgb;\n"
    "  return s / 3.0;\n"
    "}\n"
    "const vec2 C[6] = vec2[6](vec2(0.0, 0.0), vec2(1.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 0.0), vec2(1.0, 1.0), vec2(0.0, 1.0));\n"
    "void main() {\n"
    "  int id = gl_VertexID / 6;\n"
    "  vec2 c = C[gl_VertexID - id * 6];\n"
    "  float f = float(id);\n"
    "  int kind = id < 64 ? (h1(f * 3.1) < 0.42 ? 0 : 1) : (id < 70 ? 2 : (id < 86 ? 3 : 4));\n"
    "  if (uKr[kind].y == 0) { if (kind == 0) kind = 1; else if (kind == 1) kind = 0; }\n"
    "  vUv = vec2(0.0); vLight = vec3(0.0); vFog = 1.0; vGlow = 0.0;\n"
    "  if (uKr[kind].y == 0) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }\n"
    "  int s = min(uKr[kind].x + int(h1(f * 7.7) * float(uKr[kind].y)), uKr[kind].x + uKr[kind].y - 1);\n"
    "  float ang = h1(f * 1.7) * 6.2831853;\n"
    "  float rmin = kind < 2 ? 5.5 : (kind == 2 ? 12.0 : (kind == 3 ? 3.6 : 4.2));\n"
    "  float rmax = kind < 2 ? 36.0 : (kind == 2 ? 34.0 : (kind == 3 ? 15.0 : 16.0));\n"
    "  float r = mix(rmin, rmax, sqrt(h1(f * 2.3)));\n"
    "  float lx = r * cos(ang);\n"
    "  float lz = r * sin(ang);\n"
    "  if (kind < 3 && abs(lx) < 1.9) { gl_Position = vec4(2.0, 2.0, 2.0, 1.0); return; }\n"
    "  vec3 P = uOrg + uAx * lx + uAz * lz;\n"
    "  P.y = uFloorY;\n"
    "  vec4 R = uRect[s];\n"
    "  float rnd = h1(f * 5.1);\n"
    "  float scale = kind == 2 ? mix(1.3, 1.9, rnd) : (kind < 2 ? mix(0.8, 1.4, rnd) : (kind == 3 ? 1.0 : mix(0.9, 1.25, rnd)));\n"
    "  float mpp = kind < 3 ? 0.048 : (kind == 3 ? 0.017 : 0.032);\n"
    "  vec2 size = R.zw * mpp * scale;\n"
    "  if (kind == 3) P.y += 0.32 + 0.1 * sin(uTime * 1.7 + f) + uLift * h1(f * 9.3);\n"
    "  vec3 toCam = uCam - P;\n"
    "  vec3 right = normalize(vec3(toCam.z, 0.0, -toCam.x));\n"
    "  vec3 W = P + right * (c.x - 0.5) * size.x + vec3(0.0, c.y * size.y, 0.0);\n"
    "  gl_Position = uVP * vec4(W, 1.0);\n"
    "  float fr = kind == 4 ? floor(mod(uTime * 5.0 + f * 1.37, uFr[s])) : 0.0;\n"
    "  float cu = h1(f * 4.4) < 0.5 ? c.x : 1.0 - c.x;\n"
    "  vUv = vec2(R.x + fr * R.z + 0.5 + cu * (R.z - 1.0), R.y + 0.5 + (1.0 - c.y) * (R.w - 1.0)) / uAtlasSize;\n"
    "  vec3 tint = uHor / max(max(uHor.r, max(uHor.g, uHor.b)), 0.05);\n"
    "  vec3 amb3 = uAmb * mix(vec3(1.0), tint, 0.6);\n"
    "  float sx = clamp(dot(P - uOrg, uAx) * 0.12 + 0.5, 0.0, 1.0);\n"
    "  vec3 cl = band(0.17); vec3 cm = band(0.5); vec3 cr = band(0.83);\n"
    "  vec3 sl = sx < 0.5 ? mix(cl, cm, sx * 2.0) : mix(cm, cr, sx * 2.0 - 1.0);\n"
    "  vec3 Lp = uOrg - uAz * 3.0;\n"
    "  vec3 dl = Lp - P;\n"
    "  vLight = amb3 * 1.15 + sl * (1.3 / (1.0 + dot(dl, dl) * 0.06));\n"
    "  vFog = 1.0 - exp(-length((P - uCam).xz) * 0.055);\n"
    "  vGlow = kind == 3 ? 0.45 : (kind == 4 ? 0.15 : 0.0);\n"
    "}\n";
static const char *PROP_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uTex; uniform vec3 uHor; uniform float uAmb; uniform float uSrgb;\n"
    "in vec2 vUv; in vec3 vLight; in float vFog; in float vGlow; out vec4 o;\n"
    "void main() {\n"
    "  vec4 t = texture(uTex, vUv);\n"
    "  if (t.a < 0.5) discard;\n"
    "  vec3 alb = t.rgb / t.a;\n"
    "  vec3 c = alb * vLight + alb * vGlow;\n"
    "  c = mix(c, uHor * (0.4 + 0.9 * uAmb), vFog);\n"
    "  if (uSrgb > 0.5) c = pow(max(c, vec3(0.0)), vec3(2.2));\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

// the pointer ball's skins, unlocked by hours spent in the app: top, bottom, band, marks (rgb each), and the pattern of the marks
// (0 none, 1 side stripes, 2 dots, 3 bands, 4 bumps)
static const float SKINS[15][13] = {
    {0.90f, 0.10f, 0.12f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.00f, 0.00f, 0.00f, 0},  // Poke Ball
    {0.10f, 0.36f, 0.88f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.90f, 0.10f, 0.12f, 1},  // Great Ball
    {0.13f, 0.13f, 0.15f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.98f, 0.80f, 0.10f, 1},  // Ultra Ball
    {0.96f, 0.96f, 0.96f, 0.96f, 0.96f, 0.96f, 0.85f, 0.10f, 0.10f, 0.00f, 0.00f, 0.00f, 0},  // Premier Ball
    {0.10f, 0.10f, 0.11f, 0.12f, 0.12f, 0.13f, 0.95f, 0.75f, 0.25f, 0.95f, 0.75f, 0.25f, 3},  // Luxury Ball
    {0.98f, 0.55f, 0.70f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.98f, 0.55f, 0.70f, 4},  // Heal Ball
    {0.20f, 0.70f, 0.60f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.04f, 0.15f, 0.12f, 2},  // Net Ball
    {0.92f, 0.82f, 0.28f, 0.40f, 0.65f, 0.30f, 0.20f, 0.30f, 0.12f, 0.25f, 0.45f, 0.20f, 2},  // Nest Ball
    {0.15f, 0.30f, 0.75f, 0.55f, 0.80f, 0.95f, 0.04f, 0.04f, 0.04f, 0.45f, 0.65f, 0.98f, 3},  // Dive Ball
    {0.95f, 0.82f, 0.20f, 0.75f, 0.12f, 0.12f, 0.04f, 0.04f, 0.04f, 0.04f, 0.04f, 0.04f, 3},  // Repeat Ball
    {0.88f, 0.12f, 0.12f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.04f, 0.04f, 0.04f, 3},  // Timer Ball
    {0.15f, 0.55f, 0.95f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.98f, 0.85f, 0.15f, 1},  // Quick Ball
    {0.20f, 0.55f, 0.30f, 0.10f, 0.10f, 0.11f, 0.90f, 0.40f, 0.10f, 0.00f, 0.00f, 0.00f, 0},  // Dusk Ball
    {0.75f, 0.05f, 0.10f, 0.08f, 0.08f, 0.09f, 0.95f, 0.75f, 0.25f, 0.95f, 0.75f, 0.25f, 1},  // Cherish Ball
    {0.55f, 0.20f, 0.75f, 0.96f, 0.96f, 0.96f, 0.04f, 0.04f, 0.04f, 0.95f, 0.45f, 0.75f, 4},  // Master Ball
};
static volatile int g_skin;  // which one the player chose

/** The ball's colours for the program in use (the ball's own, or the controller plate's). */
static void skin_uniforms(GLuint prog) {
    const float *s = SKINS[g_skin < 0 || g_skin > 14 ? 0 : g_skin];
    glUniform3f(glGetUniformLocation(prog, "uTop"), s[0], s[1], s[2]);
    glUniform3f(glGetUniformLocation(prog, "uBot"), s[3], s[4], s[5]);
    glUniform3f(glGetUniformLocation(prog, "uBand"), s[6], s[7], s[8]);
    GLint m = glGetUniformLocation(prog, "uMark");
    if (m >= 0) glUniform3f(m, s[9], s[10], s[11]);
    GLint pt = glGetUniformLocation(prog, "uPat");
    if (pt >= 0) glUniform1f(pt, s[12]);
}

/** The player picked a ball skin (an index into SKINS). */
JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeSetBall(JNIEnv *env, jclass cls, jint idx) {
    g_skin = idx < 0 ? 0 : idx > 14 ? 14 : idx;
}
// the pointer ball, turning with the hand
static const char *BALL_VS =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos;\n"
    "uniform mat4 uMVP; uniform mat3 uRot; out vec3 vL; out vec3 vN;\n"
    "void main() { vL = aPos; vN = uRot * aPos; gl_Position = uMVP * vec4(aPos, 1.0); }\n";
static const char *BALL_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform float uKind; uniform float uSrgb; uniform float uAmb; uniform vec3 uTint; uniform float uAlpha;\n"
    "uniform vec3 uTop; uniform vec3 uBot; uniform vec3 uBand; uniform vec3 uMark; uniform float uPat;\n"
    "in vec3 vL; in vec3 vN; out vec4 o;\n"
    "void main() {\n"
    "  vec3 n = normalize(vL);\n"
    "  if (uKind > 1.5) {\n"  // the faint bubble that shows where a station's zone is
    "    vec3 t = uTint; if (uSrgb > 0.5) t = pow(t, vec3(2.2));\n"
    "    o = vec4(t, uAlpha); return;\n"
    "  }\n"
    "  vec3 col = n.y > 0.0 ? uTop : uBot;\n"
    "  float up = smoothstep(0.02, 0.08, n.y);\n"
    "  float az = atan(n.x, n.z);\n"
    "  if (uPat > 0.5 && uPat < 1.5) {\n"  // 1: two stripes on the sides
    "    float side = smoothstep(0.50, 0.58, abs(n.x)) * smoothstep(0.60, 0.50, abs(n.z));\n"
    "    col = mix(col, uMark, side * up);\n"
    "  } else if (uPat > 1.5 && uPat < 2.5) {\n"  // 2: a mesh of dots over the top half
    "    vec2 g = fract(vec2(az * 2.4, n.y * 11.0)) - 0.5;\n"
    "    col = mix(col, uMark, (1.0 - smoothstep(0.17, 0.24, length(g))) * up);\n"
    "  } else if (uPat > 2.5 && uPat < 3.5) {\n"  // 3: bands round the top half
    "    col = mix(col, uMark, (1.0 - smoothstep(0.07, 0.11, abs(fract(n.y * 7.0) - 0.5))) * up * step(0.15, n.y));\n"
    "  } else if (uPat > 3.5) {\n"  // 4: two round bumps
    "    float d = min(length(n - normalize(vec3(0.82, 0.42, 0.0))), length(n - normalize(vec3(-0.82, 0.42, 0.0))));\n"
    "    col = mix(col, uMark, 1.0 - smoothstep(0.17, 0.21, d));\n"
    "  }\n"
    "  col = mix(col, uBand, smoothstep(0.075, 0.055, abs(n.y)));\n"
    "  float a = length(n.xy);\n"
    "  if (n.z < 0.0) {\n"
    "    col = mix(col, vec3(0.04), smoothstep(0.25, 0.23, a));\n"
    "    col = mix(col, vec3(0.98), smoothstep(0.15, 0.13, a));\n"
    "  }\n"
    "  vec3 W = normalize(vN);\n"
    "  float lam = 0.42 + 0.58 * max(dot(W, normalize(vec3(0.3, 0.9, 0.4))), 0.0);\n"
    "  col *= lam * (0.8 + 0.4 * uAmb) ;\n"
    "  col += vec3(0.25) * pow(max(dot(W, normalize(vec3(0.35, 0.85, 0.5))), 0.0), 24.0);\n"
    "  if (uSrgb > 0.5) col = pow(col, vec3(2.2));\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";// the Touch controller drawn for the hands: a plain mesh with a Poke Ball painted on its top plate
static const char *CTRL_VS =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec3 aCol; layout(location=3) in vec2 aUv;\n"
    "uniform mat4 uMVP; uniform mat3 uRot; out vec3 vN; out vec3 vCol; out vec2 vUv;\n"
    "void main() { vN = uRot * aNrm; vCol = aCol; vUv = aUv; gl_Position = uMVP * vec4(aPos, 1.0); }\n";
static const char *CTRL_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform float uSrgb; uniform float uAmb;\n"
    "in vec3 vN; in vec3 vCol; in vec2 vUv; out vec4 o;\n"
    "void main() {\n"
    "  vec3 col = vCol;\n"
    "  float r = length(vUv);\n"
    "  if (abs(vUv.x) < 2.0) {\n"  // the painted top plate: red above, white below, black belt, centre button
    "    col = vUv.y > 0.0 ? vec3(0.90, 0.10, 0.12) : vec3(0.96);\n"
    "    col = mix(col, vec3(0.04), smoothstep(0.11, 0.08, abs(vUv.y)));\n"
    "    col = mix(col, vec3(0.04), smoothstep(0.42, 0.39, r));\n"
    "    col = mix(col, vec3(0.98), smoothstep(0.28, 0.25, r));\n"
    "    col = mix(col, vec3(0.04), smoothstep(0.90, 0.94, r));\n"
    "  }\n"
    "  vec3 W = normalize(vN);\n"
    "  float lam = 0.42 + 0.58 * max(dot(W, normalize(vec3(0.3, 0.9, 0.4))), 0.0);\n"
    "  col *= lam * (0.8 + 0.4 * uAmb);\n"
    "  col += vec3(0.20) * pow(max(dot(W, normalize(vec3(0.35, 0.85, 0.5))), 0.0), 24.0);\n"
    "  if (uSrgb > 0.5) col = pow(col, vec3(2.2));\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

// the real Quest controller, textured; the black top plate is repainted as a Poke Ball (red front half, white back half split
// along the line from the plate's middle through the thumbstick, which becomes the button) and the thumbstick cap is white
static const char *CTL2_VS =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec2 aUv; layout(location=3) in float aPart;\n"
    "uniform mat4 uMVP; uniform mat3 uRot; out vec3 vP; out vec3 vNL; out vec3 vN; out vec2 vUv; out float vPart; out float vPress;\n"
    // the moving parts: slot 0 thumbstick, 1 trigger, 2 squeeze, 3 A/X, 4 B/Y; each turns about a pivot and slides when pressed
    "uniform vec3 uPiv[5]; uniform vec4 uAA[5]; uniform vec3 uTr[5]; uniform float uVal[5];\n"
    "uniform vec3 uTX; uniform vec3 uTY; uniform vec2 uTA; uniform vec2 uTilt;\n"
    "vec3 rotA(vec3 v, vec3 ax, float a) { float c = cos(a), s = sin(a); return v * c + cross(ax, v) * s + ax * dot(ax, v) * (1.0 - c); }\n"
    "void main() {\n"
    "  vec3 p = aPos; vec3 n = aNrm; float pr = 0.0; int sl = -1;\n"
    "  if (aPart > 0.5 && aPart < 1.5) sl = 0; else if (aPart > 2.5 && aPart < 3.5) sl = 1; else if (aPart > 3.5 && aPart < 4.5) sl = 2;\n"
    "  else if (aPart > 4.5 && aPart < 5.5) sl = 3; else if (aPart > 5.5) sl = 4;\n"
    "  if (sl >= 0) {\n"
    "    float v = uVal[sl]; pr = v; vec3 pv = uPiv[sl];\n"
    "    if (sl == 0) {\n"
    "      p = pv + rotA(p - pv, uTX, uTA.x * uTilt.x); n = rotA(n, uTX, uTA.x * uTilt.x);\n"
    "      p = pv + rotA(p - pv, uTY, uTA.y * uTilt.y); n = rotA(n, uTY, uTA.y * uTilt.y);\n"
    "      pr = max(v, smoothstep(0.45, 0.75, length(uTilt)));\n"
    "    } else {\n"
    "      p = pv + rotA(p - pv, uAA[sl].xyz, uAA[sl].w * v); n = rotA(n, uAA[sl].xyz, uAA[sl].w * v);\n"
    "    }\n"
    "    p += uTr[sl] * v * 2.5;\n"
    "  }\n"
    "  vP = aPos; vNL = aNrm; vN = uRot * n; vUv = aUv; vPart = aPart; vPress = smoothstep(0.2, 0.8, pr);\n"
    "  gl_Position = uMVP * vec4(p, 1.0);\n"
    "}\n";
static const char *CTL2_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uTex; uniform vec4 uPlate; uniform vec3 uStick; uniform vec3 uNorm; uniform float uSrgb; uniform float uAmb;\n"
    "uniform vec3 uTop; uniform vec3 uBot; uniform vec3 uBand;\n"
    "in vec3 vP; in vec3 vNL; in vec3 vN; in vec2 vUv; in float vPart; in float vPress; out vec4 o;\n"
    "void main() {\n"
    "  vec3 col = texture(uTex, vUv).rgb;\n"
    "  float luma = dot(col, vec3(0.3, 0.59, 0.11));\n"
    "  vec3 pn = normalize(uNorm);\n"  // measured inside the plate's own (tilted) plane, so circles stay round
    "  vec3 rc = vP - uPlate.xyz; rc -= pn * dot(rc, pn);\n"
    "  vec3 sd = uStick - uPlate.xyz; sd -= pn * dot(sd, pn);\n"
    "  vec3 pax = normalize(sd);\n"
    "  float side = dot(rc, cross(pn, pax));\n"
    "  vec3 rs3 = vP - uStick; rs3 -= pn * dot(rs3, pn);\n"
    "  float rr = length(rc);\n"
    "  if (vPart < 0.5) {\n"
    "    float dark = (1.0 - smoothstep(0.3, 0.5, luma)) * (1.0 - smoothstep(uPlate.w * 0.98, uPlate.w * 1.12, rr));\n"
    "    vec3 paint = side > 0.0 ? uTop : uBot;\n"
    "    paint = mix(uBand, paint, smoothstep(0.0012, 0.0024, abs(side)));\n"
    "    paint = mix(vec3(0.03), paint, smoothstep(0.0112, 0.0125, length(rs3)));\n"
    "    paint = mix(vec3(0.03), paint, 1.0 - smoothstep(uPlate.w * 0.90, uPlate.w * 0.96, rr));\n"
    "    col = mix(col, paint, dark);\n"
    "  } else if (vPart < 1.5) {\n"
    "    col = vNL.y > 0.6 ? vec3(0.98) : vec3(0.05);\n"
    "  }\n"
    "  col = mix(col, vec3(1.0, 0.82, 0.12), 0.6 * vPress);\n"  // a part that is being pressed lights up
    "  vec3 W = normalize(vN);\n"
    "  float lam = 0.45 + 0.55 * max(dot(W, normalize(vec3(0.3, 0.9, 0.4))), 0.0);\n"
    "  col *= lam * (0.8 + 0.4 * uAmb);\n"
    "  col += vec3(0.10) * pow(max(dot(W, normalize(vec3(0.35, 0.85, 0.5))), 0.0), 24.0);\n"
    "  if (uSrgb > 0.5) col = pow(col, vec3(2.2));\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

// the landmark models: lit by the room's ambient light, a little sun and the screen, and fogged like everything else
static const char *MODEL_VS =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location=0) in vec3 aPos; layout(location=1) in vec3 aNrm; layout(location=2) in vec3 aCol;\n"
    "uniform mat4 uVP; uniform vec3 uCam; uniform float uFloorY; uniform vec3 uHor; uniform float uAmb;\n"
    "uniform vec3 uOrg; uniform vec3 uAx; uniform vec3 uAz; uniform vec3 uSpot; uniform sampler2D uSmall;\n"
    "out vec3 vCol; out float vFog;\n"
    "vec3 band(float x) {\n"
    "  vec3 s = vec3(0.0);\n"
    "  for (int j = 0; j < 3; j++) s += textureLod(uSmall, vec2(x, 0.2 + 0.3 * float(j)), 0.0).rgb;\n"
    "  return s / 3.0;\n"
    "}\n"
    "void main() {\n"
    "  float c = cos(uSpot.z), s = sin(uSpot.z);\n"
    "  vec3 lp = vec3(aPos.x * c + aPos.z * s, aPos.y, -aPos.x * s + aPos.z * c);\n"
    "  vec3 ln = vec3(aNrm.x * c + aNrm.z * s, aNrm.y, -aNrm.x * s + aNrm.z * c);\n"
    "  vec3 base = vec3(uOrg.x, uFloorY, uOrg.z) + uAx * uSpot.x + uAz * uSpot.y;\n"
    "  vec3 W = base + uAx * lp.x + vec3(0.0, lp.y, 0.0) + uAz * lp.z;\n"
    "  vec3 N = normalize(uAx * ln.x + vec3(0.0, ln.y, 0.0) + uAz * ln.z);\n"
    "  gl_Position = uVP * vec4(W, 1.0);\n"
    "  vec3 tint = uHor / max(max(uHor.r, max(uHor.g, uHor.b)), 0.05);\n"
    "  vec3 amb3 = uAmb * mix(vec3(1.0), tint, 0.6);\n"
    "  float sx = clamp(dot(base - uOrg, uAx) * 0.12 + 0.5, 0.0, 1.0);\n"
    "  vec3 cl = band(0.17); vec3 cm = band(0.5); vec3 cr = band(0.83);\n"
    "  vec3 sl = sx < 0.5 ? mix(cl, cm, sx * 2.0) : mix(cm, cr, sx * 2.0 - 1.0);\n"
    "  vec3 toScreen = (uOrg - uAz * 3.0) - W;\n"
    "  float lam = 0.4 + 0.6 * max(dot(N, normalize(toScreen)), 0.0);\n"
    "  float sun = max(dot(N, normalize(vec3(0.3, 0.8, 0.5))), 0.0);\n"
    "  vec3 lit = amb3 * (0.75 + 0.5 * sun) + sl * (1.3 * lam / (1.0 + dot(toScreen, toScreen) * 0.02));\n"
    "  vCol = aCol * lit;\n"
    "  vFog = 1.0 - exp(-length((W - uCam).xz) * 0.04);\n"
    "}\n";
static const char *MODEL_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uHor; uniform float uAmb; uniform float uSrgb;\n"
    "in vec3 vCol; in float vFog; out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = mix(vCol, uHor * (0.4 + 0.9 * uAmb), vFog);\n"
    "  if (uSrgb > 0.5) c = pow(max(c, vec3(0.0)), vec3(2.2));\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";
static GLuint g_model;
static GLuint g_prop, g_ball, g_vao_ball, g_vbo_ball;
static int g_ball_verts;
static GLuint g_ctl, g_vao_ctl, g_vbo_ctl, g_ctl2;
static int g_ctl_verts;

// ---- the controller mesh: pos, normal, colour, plate coordinates (11 floats per corner), built once ------------------
static float *g_cm;
static int g_cm_n, g_cm_cap;

static void cm_vert(v3 p, v3 n, float r, float g, float b, float u, float v) {
    if (g_cm_n + 11 > g_cm_cap) {
        g_cm_cap = g_cm_cap ? g_cm_cap * 2 : 4096;
        g_cm = realloc(g_cm, (size_t) g_cm_cap * sizeof(float));
    }
    float *f = g_cm + g_cm_n;
    f[0] = p.x; f[1] = p.y; f[2] = p.z; f[3] = n.x; f[4] = n.y; f[5] = n.z; f[6] = r; f[7] = g; f[8] = b; f[9] = u; f[10] = v;
    g_cm_n += 11;
}

static void cm_basis(v3 axis, v3 *a, v3 *b) {
    v3 h = fabsf(axis.y) < 0.9f ? v3make(0, 1, 0) : v3make(1, 0, 0);
    *a = v3norm(v3cross(h, axis));
    *b = v3cross(axis, *a);
}

/** A flat disc facing n; paint 1 gives it plate coordinates (v along 'up' projected onto the disc), 0 a plain colour. */
static void cm_disc(v3 c, v3 n, v3 up, float rad, float cr, float cg, float cb, int paint) {
    v3 f = v3norm(v3sub(up, v3mul(n, v3dot(up, n))));
    v3 s = v3cross(f, n);
    enum { SEG = 32 };
    for (int i = 0; i < SEG; i++) {
        float a0 = 6.2831853f * i / SEG, a1 = 6.2831853f * (i + 1) / SEG;
        float u0 = cosf(a0), v0 = sinf(a0), u1 = cosf(a1), v1 = sinf(a1);
        v3 p0 = v3add(c, v3add(v3mul(s, u0 * rad), v3mul(f, v0 * rad)));
        v3 p1 = v3add(c, v3add(v3mul(s, u1 * rad), v3mul(f, v1 * rad)));
        float pu = paint ? 1.0f : 9.0f;
        cm_vert(c, n, cr, cg, cb, paint ? 0.0f : 9.0f, 0.0f);
        cm_vert(p0, n, cr, cg, cb, paint ? u0 : pu, paint ? v0 : pu);
        cm_vert(p1, n, cr, cg, cb, paint ? u1 : pu, paint ? v1 : pu);
    }
}

/** A tube from base along axis (unit) for len with a flat cap at each end. */
static void cm_tube(v3 base, v3 axis, float len, float rad, float cr, float cg, float cb) {
    v3 a, b;
    cm_basis(axis, &a, &b);
    enum { SEG = 16 };
    v3 top = v3add(base, v3mul(axis, len));
    for (int i = 0; i < SEG; i++) {
        float a0 = 6.2831853f * i / SEG, a1 = 6.2831853f * (i + 1) / SEG;
        v3 n0 = v3add(v3mul(a, cosf(a0)), v3mul(b, sinf(a0))), n1 = v3add(v3mul(a, cosf(a1)), v3mul(b, sinf(a1)));
        v3 p0 = v3add(base, v3mul(n0, rad)), p1 = v3add(base, v3mul(n1, rad));
        v3 q0 = v3add(top, v3mul(n0, rad)), q1 = v3add(top, v3mul(n1, rad));
        cm_vert(p0, n0, cr, cg, cb, 9, 9); cm_vert(q0, n0, cr, cg, cb, 9, 9); cm_vert(p1, n1, cr, cg, cb, 9, 9);
        cm_vert(p1, n1, cr, cg, cb, 9, 9); cm_vert(q0, n0, cr, cg, cb, 9, 9); cm_vert(q1, n1, cr, cg, cb, 9, 9);
        cm_vert(base, v3mul(axis, -1), cr, cg, cb, 9, 9); cm_vert(p1, v3mul(axis, -1), cr, cg, cb, 9, 9); cm_vert(p0, v3mul(axis, -1), cr, cg, cb, 9, 9);
        cm_vert(top, axis, cr, cg, cb, 9, 9); cm_vert(q0, axis, cr, cg, cb, 9, 9); cm_vert(q1, axis, cr, cg, cb, 9, 9);
    }
}

/** The controller in the pose's own frame (origin at the aim point, -Z forward, +Y up): a handle, a rim, and the painted plate. */
static void build_controller(void) {
    v3 n = v3norm(v3make(0, 0.90f, 0.44f));         // the plate faces up and a little back, towards the thumb
    v3 plate = v3make(0, 0.004f, 0.052f);
    v3 d = v3norm(v3make(0, -0.93f, 0.37f));         // the handle runs down and a little back from under the plate
    cm_tube(v3add(plate, v3mul(n, -0.020f)), d, 0.112f, 0.0185f, 0.30f, 0.31f, 0.36f);
    cm_tube(v3add(plate, v3mul(n, -0.016f)), n, 0.012f, 0.0375f, 0.42f, 0.43f, 0.50f);   // the rim
    cm_tube(v3add(plate, v3make(0, -0.012f, -0.022f)), v3make(0, 0, -1), 0.040f, 0.0105f, 0.30f, 0.31f, 0.36f);  // the nose, pointing the way the ray goes
    cm_disc(v3add(plate, v3mul(n, -0.003f)), n, v3make(0, 0, -1), 0.0315f, 0.9f, 0.9f, 0.9f, 1);  // the painted plate
    g_ctl_verts = g_cm_n / 11;
}

static GLuint g_room;

#define SMALL_W 32
#define SMALL_H 18
static GLuint g_avg, g_small_tex[2], g_small_fbo[2];
static GLint u_avg_tex, u_avg_prev, u_avg_st, u_avg_cell, u_avg_mix;
static int g_small_cur;  // which of the two small pictures is the newest

static GLuint g_flat, g_blit, g_glow;
static GLint u_flat_mvp, u_flat_color, u_flat_srgb;
static GLint u_blit_tex, u_blit_st, u_blit_cursor, u_blit_srgb, u_blit_aspect, u_blit_bc;
static GLint u_glow_tex, u_glow_st, u_glow_mvp, u_glow_half, u_glow_gain, u_glow_srgb, u_glow_margin;
static GLuint g_ext_tex;                 // the WebView's picture
static GLuint g_vao_empty, g_vao_cube, g_vao_lines, g_vao_glow, g_vao_cyl;
#define CYL_SIDES 20
#define CYL_VERTS (CYL_SIDES * 6)
static GLuint g_vbo_cube, g_vbo_lines, g_vbo_glow, g_ibo_glow;
static int g_line_verts, g_glow_indices;
static float g_st_mat[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
static int g_srgb;

#define GLOW_MARGIN 0.95f
#define GLOW_NX 96
#define GLOW_NY 32
// the glow sheet, in the screen's own frame (centre at the origin, facing -Z), arc length s and height t in metres;
// rebuilt when the screen's shape changes
static void glow_upload(void) {
    float hw = SCR_WIDTH * 0.5f + GLOW_MARGIN, hh = SCR_HEIGHT * 0.5f + GLOW_MARGIN, rg = SCR_RADIUS + 0.04f;
    int nv = (GLOW_NX + 1) * (GLOW_NY + 1);
    float *verts = malloc((size_t) nv * 5 * sizeof(float));
    int vi = 0;
    for (int j = 0; j <= GLOW_NY; j++) {
        for (int i = 0; i <= GLOW_NX; i++) {
            float s = -hw + 2 * hw * i / GLOW_NX, t = -hh + 2 * hh * j / GLOW_NY;
            float th = s / SCR_RADIUS;
            verts[vi++] = rg * sinf(th);
            verts[vi++] = t;
            verts[vi++] = -rg * cosf(th);
            verts[vi++] = s;
            verts[vi++] = t;
        }
    }
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo_glow);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) nv * 5 * sizeof(float), verts, GL_DYNAMIC_DRAW);
    free(verts);
}

static void gl_setup(void) {
    g_flat = program(FLAT_VS, FLAT_FS);
    u_flat_mvp = glGetUniformLocation(g_flat, "uMVP");
    u_flat_color = glGetUniformLocation(g_flat, "uColor");
    u_flat_srgb = glGetUniformLocation(g_flat, "uSrgb");
    g_blit = program(BLIT_VS, BLIT_FS);
    u_blit_tex = glGetUniformLocation(g_blit, "uTex");
    u_blit_st = glGetUniformLocation(g_blit, "uST");
    u_blit_cursor = glGetUniformLocation(g_blit, "uCursor");
    u_blit_srgb = glGetUniformLocation(g_blit, "uSrgb");
    u_blit_aspect = glGetUniformLocation(g_blit, "uAspect");
    u_blit_bc = glGetUniformLocation(g_blit, "uBC");
    g_glow = program(GLOW_VS, GLOW_FS);
    u_glow_tex = glGetUniformLocation(g_glow, "uSmall");
    u_glow_mvp = glGetUniformLocation(g_glow, "uMVP");
    u_glow_half = glGetUniformLocation(g_glow, "uHalf");
    u_glow_gain = glGetUniformLocation(g_glow, "uGain");
    u_glow_srgb = glGetUniformLocation(g_glow, "uSrgb");
    u_glow_margin = glGetUniformLocation(g_glow, "uMargin");

    g_room = program(ROOM_VS, ROOM_FS);
    g_prop = program(PROP_VS, PROP_FS);
    g_ball = program(BALL_VS, BALL_FS);
    g_model = program(MODEL_VS, MODEL_FS);
    g_ctl = program(CTRL_VS, CTRL_FS);
    g_ctl2 = program(CTL2_VS, CTL2_FS);
    build_controller();
    glGenVertexArrays(1, &g_vao_ctl);
    glGenBuffers(1, &g_vbo_ctl);
    glBindVertexArray(g_vao_ctl);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo_ctl);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) g_cm_n * sizeof(float), g_cm, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 44, (void *) 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 44, (void *) 12);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 44, (void *) 24);
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 2, GL_FLOAT, GL_FALSE, 44, (void *) 36);
    glBindVertexArray(0);
    free(g_cm);
    g_cm = NULL;
    {   // a unit sphere for the hands: 12 bands of 24 quads
        enum { LAT = 12, LON = 24 };
        static float sph[LAT * LON * 6 * 3];
        int n = 0;
        for (int i = 0; i < LAT; i++) {
            for (int j = 0; j < LON; j++) {
                float t0 = 3.14159265f * i / LAT, t1 = 3.14159265f * (i + 1) / LAT;
                float p0 = 6.2831853f * j / LON, p1 = 6.2831853f * (j + 1) / LON;
                float v[4][3] = {{sinf(t0) * cosf(p0), cosf(t0), sinf(t0) * sinf(p0)}, {sinf(t0) * cosf(p1), cosf(t0), sinf(t0) * sinf(p1)},
                                 {sinf(t1) * cosf(p0), cosf(t1), sinf(t1) * sinf(p0)}, {sinf(t1) * cosf(p1), cosf(t1), sinf(t1) * sinf(p1)}};
                int tri[6] = {0, 2, 1, 1, 2, 3};
                for (int k = 0; k < 6; k++) { memcpy(sph + n, v[tri[k]], 12); n += 3; }
            }
        }
        g_ball_verts = n / 3;
        glGenVertexArrays(1, &g_vao_ball);
        glGenBuffers(1, &g_vbo_ball);
        glBindVertexArray(g_vao_ball);
        glBindBuffer(GL_ARRAY_BUFFER, g_vbo_ball);
        glBufferData(GL_ARRAY_BUFFER, sizeof sph, sph, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *) 0);
        glBindVertexArray(0);
    }

    g_avg = program(BLIT_VS, AVG_FS);
    u_avg_tex = glGetUniformLocation(g_avg, "uTex");
    u_avg_prev = glGetUniformLocation(g_avg, "uPrev");
    u_avg_st = glGetUniformLocation(g_avg, "uST");
    u_avg_cell = glGetUniformLocation(g_avg, "uCell");
    u_avg_mix = glGetUniformLocation(g_avg, "uMix");
    static unsigned char black[SMALL_W * SMALL_H * 4];
    glGenTextures(2, g_small_tex);
    glGenFramebuffers(2, g_small_fbo);
    for (int i = 0; i < 2; i++) {
        glBindTexture(GL_TEXTURE_2D, g_small_tex[i]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, SMALL_W, SMALL_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, black);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, g_small_fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_small_tex[i], 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);

    // the WebView's picture
    glGenTextures(1, &g_ext_tex);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, g_ext_tex);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glGenVertexArrays(1, &g_vao_empty);

    // unit cube
    static const float cube[] = {
        -.5f,-.5f,-.5f, .5f,-.5f,-.5f, .5f,.5f,-.5f,  -.5f,-.5f,-.5f, .5f,.5f,-.5f, -.5f,.5f,-.5f,
        -.5f,-.5f, .5f, .5f,.5f, .5f, .5f,-.5f, .5f,  -.5f,-.5f, .5f, -.5f,.5f, .5f, .5f,.5f, .5f,
        -.5f,-.5f,-.5f, -.5f,.5f,-.5f, -.5f,.5f, .5f, -.5f,-.5f,-.5f, -.5f,.5f, .5f, -.5f,-.5f, .5f,
         .5f,-.5f,-.5f,  .5f,.5f, .5f,  .5f,.5f,-.5f,  .5f,-.5f,-.5f,  .5f,-.5f, .5f,  .5f,.5f, .5f,
        -.5f,-.5f,-.5f, -.5f,-.5f, .5f,  .5f,-.5f, .5f, -.5f,-.5f,-.5f,  .5f,-.5f, .5f,  .5f,-.5f,-.5f,
        -.5f, .5f,-.5f,  .5f, .5f, .5f, -.5f, .5f, .5f, -.5f, .5f,-.5f,  .5f, .5f,-.5f,  .5f, .5f, .5f};
    glGenVertexArrays(1, &g_vao_cube);
    glGenBuffers(1, &g_vbo_cube);
    glBindVertexArray(g_vao_cube);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo_cube);
    glBufferData(GL_ARRAY_BUFFER, sizeof cube, cube, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *) 0);

    // a round tube (radius 0.5, along z from -0.5 to 0.5), for the laser
    {
        static float cyl[CYL_VERTS * 3];
        int k = 0;
        for (int i = 0; i < CYL_SIDES; i++) {
            float a0 = 6.2831853f * i / CYL_SIDES, a1 = 6.2831853f * (i + 1) / CYL_SIDES;
            float x0 = 0.5f * cosf(a0), y0 = 0.5f * sinf(a0), x1 = 0.5f * cosf(a1), y1 = 0.5f * sinf(a1);
            float q[18] = {x0, y0, -0.5f, x1, y1, -0.5f, x1, y1, 0.5f,  x0, y0, -0.5f, x1, y1, 0.5f, x0, y0, 0.5f};
            memcpy(cyl + k, q, sizeof q);
            k += 18;
        }
        GLuint vb;
        glGenVertexArrays(1, &g_vao_cyl);
        glGenBuffers(1, &vb);
        glBindVertexArray(g_vao_cyl);
        glBindBuffer(GL_ARRAY_BUFFER, vb);
        glBufferData(GL_ARRAY_BUFFER, sizeof cyl, cyl, GL_STATIC_DRAW);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *) 0);
    }

    // floor grid, 0.5 m squares, 14 m across
    static float lines[2 * 2 * 29 * 3];
    int n = 0;
    for (int i = -14; i <= 14; i++) {
        float p = i * 0.5f;
        float a[6] = {-7, 0, p, 7, 0, p}, b[6] = {p, 0, -7, p, 0, 7};
        memcpy(lines + n, a, sizeof a); n += 6;
        memcpy(lines + n, b, sizeof b); n += 6;
    }
    g_line_verts = n / 3;
    glGenVertexArrays(1, &g_vao_lines);
    glGenBuffers(1, &g_vbo_lines);
    glBindVertexArray(g_vao_lines);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo_lines);
    glBufferData(GL_ARRAY_BUFFER, sizeof lines, lines, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *) 0);

    // the glow sheet: its triangles never change (glow_upload fills in the positions, again whenever the screen's shape does)
    unsigned short *idx = malloc((size_t) GLOW_NX * GLOW_NY * 6 * sizeof(unsigned short));
    int ii = 0;
    for (int j = 0; j < GLOW_NY; j++) {
        for (int i = 0; i < GLOW_NX; i++) {
            unsigned short a = (unsigned short) (j * (GLOW_NX + 1) + i), b = (unsigned short) (a + 1),
                           c = (unsigned short) (a + GLOW_NX + 1), d = (unsigned short) (c + 1);
            idx[ii++] = a; idx[ii++] = b; idx[ii++] = c;
            idx[ii++] = b; idx[ii++] = d; idx[ii++] = c;
        }
    }
    g_glow_indices = ii;
    glGenVertexArrays(1, &g_vao_glow);
    glGenBuffers(1, &g_vbo_glow);
    glGenBuffers(1, &g_ibo_glow);
    glBindVertexArray(g_vao_glow);
    glow_upload();
    glBindVertexArray(g_vao_glow);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo_glow);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo_glow);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr) ii * sizeof(unsigned short), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 20, (void *) 0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 20, (void *) 12);
    glBindVertexArray(0);
    free(idx);
}

// ---- OpenXR ---------------------------------------------------------------------------------------------------

#define CHECK(call)                                                                  \
    do {                                                                             \
        XrResult r_ = (call);                                                        \
        if (XR_FAILED(r_)) {                                                         \
            vlog("OpenXR call failed (%d): %s", (int) r_, #call);                    \
            return 0;                                                                \
        }                                                                            \
    } while (0)

typedef struct {
    XrSwapchain sc;
    uint32_t count;
    XrSwapchainImageOpenGLESKHR *img;
    GLuint *fbo;
    int w, h;
    int ready;  // an image has been handed over at least once, so a layer may use it
} chain_t;

static XrInstance g_inst;
static XrSystemId g_sys;
static XrSession g_session;
static XrSpace g_space;
static chain_t g_eye[2], g_screen, g_kb, g_wr, g_sp;
static chain_t g_ovl[2];        // the layer drawn on top of the screen: only hands and the laser, on a clear background
static int g_ovl_state;         // 0 not made yet, 1 ready, -1 could not be made
static GLuint g_depth[2];
static int g_view_w, g_view_h, g_has_cyl;
static int64_t g_format;
static XrPath g_hand[2];
static XrActionSet g_set;
static XrAction a_grip, a_aim, a_trigger, a_squeeze, a_stick, a_stickclick, a_primary, a_secondary, a_menu, a_haptic;
static XrSpace g_aim_space[2], g_grip_space[2];  // grip is where the real controller's model sits

static XrPath path_of(const char *s) {
    XrPath p = 0;
    xrStringToPath(g_inst, s, &p);
    return p;
}

static XrAction make_action(const char *name, const char *loc, XrActionType type, int both_hands) {
    XrActionCreateInfo ci = {XR_TYPE_ACTION_CREATE_INFO};
    ci.actionType = type;
    snprintf(ci.actionName, sizeof ci.actionName, "%s", name);
    snprintf(ci.localizedActionName, sizeof ci.localizedActionName, "%s", loc);
    ci.countSubactionPaths = both_hands ? 2 : 0;
    ci.subactionPaths = both_hands ? g_hand : NULL;
    XrAction a = XR_NULL_HANDLE;
    xrCreateAction(g_set, &ci, &a);
    return a;
}

static int has_ext(const XrExtensionProperties *list, uint32_t n, const char *name) {
    for (uint32_t i = 0; i < n; i++)
        if (strcmp(list[i].extensionName, name) == 0) return 1;
    return 0;
}

static int make_chain(chain_t *c, int w, int h, int with_fbo) {
    XrSwapchainCreateInfo sc = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
    sc.usageFlags = XR_SWAPCHAIN_USAGE_SAMPLED_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
    sc.format = g_format;
    sc.sampleCount = 1;
    sc.width = (uint32_t) w;
    sc.height = (uint32_t) h;
    sc.faceCount = 1;
    sc.arraySize = 1;
    sc.mipCount = 1;
    c->w = w;
    c->h = h;
    CHECK(xrCreateSwapchain(g_session, &sc, &c->sc));
    CHECK(xrEnumerateSwapchainImages(c->sc, 0, &c->count, NULL));
    c->img = calloc(c->count, sizeof(XrSwapchainImageOpenGLESKHR));
    for (uint32_t i = 0; i < c->count; i++) c->img[i].type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
    CHECK(xrEnumerateSwapchainImages(c->sc, c->count, &c->count, (XrSwapchainImageBaseHeader *) c->img));
    if (with_fbo) {
        c->fbo = calloc(c->count, sizeof(GLuint));
        glGenFramebuffers((GLsizei) c->count, c->fbo);
    }
    return 1;
}

static int chain_acquire(chain_t *c, uint32_t *index) {
    XrSwapchainImageAcquireInfo ai = {XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
    if (XR_FAILED(xrAcquireSwapchainImage(c->sc, &ai, index))) return 0;
    XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    xrWaitSwapchainImage(c->sc, &wi);
    return 1;
}

static void chain_release(chain_t *c) {
    XrSwapchainImageReleaseInfo ri = {XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
    xrReleaseSwapchainImage(c->sc, &ri);
    c->ready = 1;
}

static jobject g_activity;

static int xr_init(void) {
    PFN_xrInitializeLoaderKHR init_loader = NULL;
    xrGetInstanceProcAddr(XR_NULL_HANDLE, "xrInitializeLoaderKHR", (PFN_xrVoidFunction *) &init_loader);
    if (!init_loader) {
        vlog("no xrInitializeLoaderKHR");
        return 0;
    }
    XrLoaderInitInfoAndroidKHR li = {XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
    li.applicationVM = g_vm;
    li.applicationContext = g_activity;
    CHECK(init_loader((const XrLoaderInitInfoBaseHeaderKHR *) &li));

    uint32_t ne_count = 0;
    xrEnumerateInstanceExtensionProperties(NULL, 0, &ne_count, NULL);
    XrExtensionProperties *ex = calloc(ne_count ? ne_count : 1, sizeof(XrExtensionProperties));
    for (uint32_t i = 0; i < ne_count; i++) ex[i].type = XR_TYPE_EXTENSION_PROPERTIES;
    xrEnumerateInstanceExtensionProperties(NULL, ne_count, &ne_count, ex);
    const char *exts[3];
    int ne = 0;
    exts[ne++] = XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME;
    exts[ne++] = XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME;
    g_has_cyl = has_ext(ex, ne_count, XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME);
    if (g_has_cyl) exts[ne++] = XR_KHR_COMPOSITION_LAYER_CYLINDER_EXTENSION_NAME;
    free(ex);
    vlog("curved (cylinder) layers: %s", g_has_cyl ? "yes" : "NO, using a flat screen");

    XrInstanceCreateInfoAndroidKHR ai = {XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR};
    ai.applicationVM = g_vm;
    ai.applicationActivity = g_activity;
    XrInstanceCreateInfo ci = {XR_TYPE_INSTANCE_CREATE_INFO};
    ci.next = &ai;
    snprintf(ci.applicationInfo.applicationName, sizeof ci.applicationInfo.applicationName, "PokeBonk VR");
    snprintf(ci.applicationInfo.engineName, sizeof ci.applicationInfo.engineName, "pokebonkvr");
    ci.applicationInfo.applicationVersion = 1;
    ci.applicationInfo.engineVersion = 1;
    ci.applicationInfo.apiVersion = XR_MAKE_VERSION(1, 0, 0);
    ci.enabledExtensionCount = (uint32_t) ne;
    ci.enabledExtensionNames = exts;
    CHECK(xrCreateInstance(&ci, &g_inst));

    XrInstanceProperties props = {XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(g_inst, &props);
    vlog("OpenXR runtime: %s %d.%d.%d", props.runtimeName, (int) XR_VERSION_MAJOR(props.runtimeVersion),
         (int) XR_VERSION_MINOR(props.runtimeVersion), (int) XR_VERSION_PATCH(props.runtimeVersion));

    XrSystemGetInfo si = {XR_TYPE_SYSTEM_GET_INFO};
    si.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    CHECK(xrGetSystem(g_inst, &si, &g_sys));

    PFN_xrGetOpenGLESGraphicsRequirementsKHR get_reqs = NULL;
    xrGetInstanceProcAddr(g_inst, "xrGetOpenGLESGraphicsRequirementsKHR", (PFN_xrVoidFunction *) &get_reqs);
    if (get_reqs) {
        XrGraphicsRequirementsOpenGLESKHR reqs = {XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR};
        CHECK(get_reqs(g_inst, g_sys, &reqs));
    }

    uint32_t n = 0;
    XrViewConfigurationView vcv[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    CHECK(xrEnumerateViewConfigurationViews(g_inst, g_sys, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, vcv));
    g_view_w = (int) vcv[0].recommendedImageRectWidth;
    g_view_h = (int) vcv[0].recommendedImageRectHeight;
    vlog("eye buffers: %dx%d", g_view_w, g_view_h);

    XrGraphicsBindingOpenGLESAndroidKHR gb = {XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR};
    gb.display = g_dpy;
    gb.config = g_cfg;
    gb.context = g_ctx;
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &gb;
    sci.systemId = g_sys;
    CHECK(xrCreateSession(g_inst, &sci, &g_session));

    XrReferenceSpaceCreateInfo rsi = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsi.poseInReferenceSpace.orientation.w = 1;
    rsi.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    CHECK(xrCreateReferenceSpace(g_session, &rsi, &g_space));

    uint32_t fcount = 0;
    xrEnumerateSwapchainFormats(g_session, 0, &fcount, NULL);
    int64_t *formats = malloc(sizeof(int64_t) * (fcount ? fcount : 1));
    xrEnumerateSwapchainFormats(g_session, fcount, &fcount, formats);
    g_format = formats[0];
    int found = 0;
    for (uint32_t i = 0; i < fcount; i++) {
        if (formats[i] == GL_SRGB8_ALPHA8) { g_format = GL_SRGB8_ALPHA8; g_srgb = 1; found = 1; }
    }
    for (uint32_t i = 0; i < fcount && !found; i++)
        if (formats[i] == GL_RGBA8) g_format = GL_RGBA8;
    free(formats);
    vlog("swapchain format 0x%x (%s)", (unsigned) g_format, g_srgb ? "sRGB" : "plain");

    for (int e = 0; e < 2; e++) {
        if (!make_chain(&g_eye[e], g_view_w, g_view_h, 1)) return 0;
        glGenRenderbuffers(1, &g_depth[e]);
        glBindRenderbuffer(GL_RENDERBUFFER, g_depth[e]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, g_view_w, g_view_h);
        for (uint32_t i = 0; i < g_eye[e].count; i++) {
            glBindFramebuffer(GL_FRAMEBUFFER, g_eye[e].fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_eye[e].img[i].image, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_depth[e]);
        }
    }
    if (!make_chain(&g_screen, SCREEN_MAX_W, SCREEN_MAX_H, 1)) return 0;
    for (uint32_t i = 0; i < g_screen.count; i++) {
        glBindFramebuffer(GL_FRAMEBUFFER, g_screen.fbo[i]);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_screen.img[i].image, 0);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (!make_chain(&g_kb, KB_W, KB_H, 0)) return 0;
    if (!make_chain(&g_wr, WR_W, WR_H, 0)) return 0;
    if (!make_chain(&g_sp, SET_W, SET_H, 0)) return 0;

    // controllers
    g_hand[0] = path_of("/user/hand/left");
    g_hand[1] = path_of("/user/hand/right");
    XrActionSetCreateInfo asi = {XR_TYPE_ACTION_SET_CREATE_INFO};
    snprintf(asi.actionSetName, sizeof asi.actionSetName, "pokebonk");
    snprintf(asi.localizedActionSetName, sizeof asi.localizedActionSetName, "PokeBonk");
    CHECK(xrCreateActionSet(g_inst, &asi, &g_set));
    a_aim = make_action("aim", "Aim", XR_ACTION_TYPE_POSE_INPUT, 1);
    a_grip = make_action("grip", "Grip", XR_ACTION_TYPE_POSE_INPUT, 1);
    a_trigger = make_action("trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT, 1);
    a_squeeze = make_action("squeeze", "Squeeze", XR_ACTION_TYPE_FLOAT_INPUT, 1);
    a_stick = make_action("stick", "Thumbstick", XR_ACTION_TYPE_VECTOR2F_INPUT, 1);
    a_stickclick = make_action("stickclick", "Thumbstick click", XR_ACTION_TYPE_BOOLEAN_INPUT, 1);
    a_primary = make_action("primary", "A or X", XR_ACTION_TYPE_BOOLEAN_INPUT, 1);
    a_secondary = make_action("secondary", "B or Y", XR_ACTION_TYPE_BOOLEAN_INPUT, 1);
    a_menu = make_action("menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT, 0);
    a_haptic = make_action("haptic", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, 1);

    XrActionSuggestedBinding b[22];
    int nb = 0;
#define BIND(act, str) do { b[nb].action = (act); b[nb].binding = path_of(str); nb++; } while (0)
    BIND(a_aim, "/user/hand/left/input/aim/pose");
    BIND(a_aim, "/user/hand/right/input/aim/pose");
    BIND(a_grip, "/user/hand/left/input/grip/pose");
    BIND(a_grip, "/user/hand/right/input/grip/pose");
    BIND(a_trigger, "/user/hand/left/input/trigger/value");
    BIND(a_trigger, "/user/hand/right/input/trigger/value");
    BIND(a_squeeze, "/user/hand/left/input/squeeze/value");
    BIND(a_squeeze, "/user/hand/right/input/squeeze/value");
    BIND(a_stick, "/user/hand/left/input/thumbstick");
    BIND(a_stick, "/user/hand/right/input/thumbstick");
    BIND(a_stickclick, "/user/hand/left/input/thumbstick/click");
    BIND(a_stickclick, "/user/hand/right/input/thumbstick/click");
    BIND(a_primary, "/user/hand/left/input/x/click");
    BIND(a_primary, "/user/hand/right/input/a/click");
    BIND(a_secondary, "/user/hand/left/input/y/click");
    BIND(a_secondary, "/user/hand/right/input/b/click");
    BIND(a_menu, "/user/hand/left/input/menu/click");
    BIND(a_haptic, "/user/hand/left/output/haptic");
    BIND(a_haptic, "/user/hand/right/output/haptic");
    XrInteractionProfileSuggestedBinding sb = {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
    sb.interactionProfile = path_of("/interaction_profiles/oculus/touch_controller");
    sb.suggestedBindings = b;
    sb.countSuggestedBindings = (uint32_t) nb;
    CHECK(xrSuggestInteractionProfileBindings(g_inst, &sb));

    XrSessionActionSetsAttachInfo att = {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    att.countActionSets = 1;
    att.actionSets = &g_set;
    CHECK(xrAttachSessionActionSets(g_session, &att));
    for (int h = 0; h < 2; h++) {
        XrActionSpaceCreateInfo asp = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asp.action = a_aim;
        asp.subactionPath = g_hand[h];
        asp.poseInActionSpace.orientation.w = 1;
        CHECK(xrCreateActionSpace(g_session, &asp, &g_aim_space[h]));
        asp.action = a_grip;
        CHECK(xrCreateActionSpace(g_session, &asp, &g_grip_space[h]));
    }
    return 1;
}

// ---- the scene's layout --------------------------------------------------------------------------------------

static int g_have_base, g_recenter = 1;
static float g_psi;                    // which way the screen faces (turned about the vertical axis)
static v3 g_head, g_scr_c, g_floor;    // head at placement, centre of the screen's cylinder, a point on the floor
static v3 g_kb_p, g_kb_x, g_kb_y, g_kb_n;
static XrPosef g_kb_pose;

static v3 psi_x(void) { return v3make(cosf(g_psi), 0, -sinf(g_psi)); }
static v3 psi_z(void) { return v3make(sinf(g_psi), 0, cosf(g_psi)); }

static void place_base(const XrView views[2]) {
    v3 head = v3make((views[0].pose.position.x + views[1].pose.position.x) * 0.5f,
                     (views[0].pose.position.y + views[1].pose.position.y) * 0.5f,
                     (views[0].pose.position.z + views[1].pose.position.z) * 0.5f);
    v3 fwd = quat_rotate(views[0].pose.orientation, v3make(0, 0, -1));
    fwd.y = 0;
    fwd = v3norm(fwd);
    g_psi = atan2f(-fwd.x, -fwd.z);
    g_head = head;
    g_scr_c = v3make(head.x, head.y - 0.05f, head.z);
    g_floor = v3make(head.x, head.y - 1.65f, head.z);
    g_kb_p = v3add(head, v3add(v3mul(fwd, 0.50f), v3make(0, -0.42f, 0)));
    g_kb_n = v3norm(v3sub(head, g_kb_p));
    g_kb_x = v3norm(v3cross(v3make(0, 1, 0), g_kb_n));
    g_kb_y = v3cross(g_kb_n, g_kb_x);
    g_kb_pose.orientation = quat_from_basis(g_kb_x, g_kb_y, g_kb_n);
    g_kb_pose.position.x = g_kb_p.x;
    g_kb_pose.position.y = g_kb_p.y;
    g_kb_pose.position.z = g_kb_p.z;
    g_have_base = 1;
    g_set_user = 0;
    g_wr_user = 0;
    g_base_gen++;
    vlog("screen placed, facing %.0f degrees, eye height %.2f", g_psi * 57.2958f, head.y);
}

// ---- controllers ------------------------------------------------------------------------------------------------

typedef struct {
    int valid;
    v3 pos, ax, ay, az;  // position and the pose's three axes (az points backwards, so the ray is -az)
} hand_t;

static hand_t g_hp[2];  // aim poses: where the ray and the Poke Ball are
static hand_t g_gp[2];  // grip poses: where the real controller's model is
static float g_in[32];
// g_in layout: 0..16 gamepad buttons, 17..20 gamepad axes, 21 panel under the ray (0 none, 1 screen, 2 keyboard,
// 3 settings, 4 menu), 22 u, 23 v, 24 trigger of the hand holding the Poke Ball, 25 that hand's stick up/down (up positive),
// 26 unused, 27 which hand holds the Poke Ball (-1 none, 0 left, 1 right), 28 that hand's lower face button (A or X)

static float get_float(XrAction a, int hand) {
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = g_hand[hand];
    XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
    xrGetActionStateFloat(g_session, &gi, &st);
    return st.isActive ? st.currentState : 0.0f;
}

static float get_bool(XrAction a, int hand) {
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a;
    gi.subactionPath = hand < 0 ? XR_NULL_PATH : g_hand[hand];
    XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
    xrGetActionStateBoolean(g_session, &gi, &st);
    return st.isActive && st.currentState ? 1.0f : 0.0f;
}

static void get_stick(int hand, float *x, float *y) {
    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
    gi.action = a_stick;
    gi.subactionPath = g_hand[hand];
    XrActionStateVector2f st = {XR_TYPE_ACTION_STATE_VECTOR2F};
    xrGetActionStateVector2f(g_session, &gi, &st);
    float sx = st.isActive ? st.currentState.x : 0, sy = st.isActive ? st.currentState.y : 0;
    if (sqrtf(sx * sx + sy * sy) < 0.12f) sx = sy = 0;  // dead zone
    *x = sx;
    *y = sy;
}

static void buzz(int hand, float amplitude, float seconds) {
    XrHapticActionInfo hi = {XR_TYPE_HAPTIC_ACTION_INFO};
    hi.action = a_haptic;
    hi.subactionPath = g_hand[hand];
    XrHapticVibration v = {XR_TYPE_HAPTIC_VIBRATION};
    v.duration = (XrDuration) (seconds * 1e9);
    v.frequency = XR_FREQUENCY_UNSPECIFIED;
    v.amplitude = amplitude;
    xrApplyHapticFeedback(g_session, &hi, (const XrHapticBaseHeader *) &v);
}

static double now_s(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

static int hit_quad(v3 o, v3 d, v3 P, v3 X, v3 Y, v3 Z, float w, float h, float *t, float *u, float *v) {
    float dn = v3dot(d, Z);
    if (fabsf(dn) < 1e-5f) return 0;
    float tt = v3dot(v3sub(P, o), Z) / dn;
    if (tt < 0.02f) return 0;
    v3 rel = v3sub(v3add(o, v3mul(d, tt)), P);
    float uu = 0.5f + v3dot(rel, X) / w, vv = 0.5f - v3dot(rel, Y) / h;
    if (uu < 0 || uu > 1 || vv < 0 || vv > 1) return 0;
    *t = tt; *u = uu; *v = vv;
    return 1;
}

// the curved screen: a slice of a vertical cylinder around g_scr_c, seen from inside
static int hit_screen(v3 o, v3 d, float *t, float *u, float *v) {
    if (!g_has_cyl) {  // flat fallback, straight ahead at the same distance
        v3 Z = psi_z(), P = v3sub(g_scr_c, v3mul(Z, SCR_RADIUS));
        return hit_quad(o, d, P, psi_x(), v3make(0, 1, 0), Z, SCR_WIDTH, SCR_HEIGHT, t, u, v);
    }
    v3 xr_ = psi_x(), zr = psi_z(), oo = v3sub(o, g_scr_c);
    float ox = v3dot(oo, xr_), oz = v3dot(oo, zr), oy = oo.y;
    float dx = v3dot(d, xr_), dz = v3dot(d, zr), dy = d.y;
    float a = dx * dx + dz * dz;
    if (a < 1e-8f) return 0;
    float b = 2 * (ox * dx + oz * dz), c = ox * ox + oz * oz - SCR_RADIUS * SCR_RADIUS;
    float disc = b * b - 4 * a * c;
    if (disc < 0) return 0;
    float tt = (-b + sqrtf(disc)) / (2 * a);
    if (tt < 0.02f) return 0;
    float hx = ox + dx * tt, hz = oz + dz * tt, hy = oy + dy * tt;
    if (hz > 0) return 0;
    float uu = 0.5f + atan2f(hx, -hz) / SCR_ANGLE, vv = 0.5f - hy / SCR_HEIGHT;
    if (uu < 0 || uu > 1 || vv < 0 || vv > 1) return 0;
    *t = tt; *u = uu; *v = vv;
    return 1;
}

static float g_ray_len = 3.0f;                  // how long to draw the pointer ray
static float g_cursor_u, g_cursor_v;            // pointer dot on the screen (v from the top)
static int g_cursor_on;
static v3 g_ray_o;                              // where the laser starts (the ball's button)
static float g_inv[2][8];                       // what each hand is pressing: trigger, squeeze, A/X, B/Y, stick click, stick x, stick y
static int g_ray_panel;
static int drag_panel, prev_trig;               // dragging the settings (3) or menu (4) panel with the laser                         // the laser is on a panel (or moving one)
static v3 g_wr_p, g_wr_x, g_wr_y, g_wr_z;       // the menu panel, on the player's right
static XrPosef g_wr_pose;
static v3 g_set_p, g_set_x, g_set_y, g_set_n;   // settings panel, off to the right of the screen
static XrPosef g_set_pose;
static int g_wr_valid;

// the two stations on the player's right: [0] the Poke Ball (grab it to point), [1] the Touch controllers (put it back here)
static v3 g_stn[2];
static int g_hold = -1;                         // which hand holds the Poke Ball: -1 none, 0 left, 1 right
static int g_armed[2] = {1, 1};                 // a hand must leave the zones before it can use them again
static float g_near_t[2];                       // how close a hand is to each station (for the glow), 0 to 1

/** Where a hand is: at the grip (the palm) when the runtime gives one, otherwise a little behind the aim point. */
static v3 hand_centre(int h) {
    if (g_gp[h].valid) return g_gp[h].pos;
    return v3add(g_hp[h].pos, v3mul(g_hp[h].az, 0.06f));
}

#define BALL_R 0.042f
/** The Poke Ball held in a hand: its centre sits in the palm (the grip), turned so its button faces the way the hand
 *  points; the laser starts at the button (tip). */
static void ball_pose(int h, v3 *centre, v3 *tip) {
    v3 d = v3norm(v3mul(g_hp[h].az, -1.0f));
    if (g_gp[h].valid) {
        *centre = v3add(v3add(g_gp[h].pos, v3mul(d, 0.045f)), v3mul(g_gp[h].ay, 0.012f));
    } else {
        *centre = v3add(g_hp[h].pos, v3mul(g_hp[h].az, BALL_R));
    }
    *tip = v3add(*centre, v3mul(d, BALL_R));
}

static v3 g_body;                               // about where the player's shoulders are: follows the head slowly, never turns
static int g_body_gen = -1;

static void update_input(XrTime display_time, const XrView views[2]) {
    XrActiveActionSet active = {g_set, XR_NULL_PATH};
    XrActionsSyncInfo sync = {XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    xrSyncActions(g_session, &sync);  // "not focused" is a success code: the actions are just inactive

    for (int h = 0; h < 2; h++) {
        g_hp[h].valid = 0;
        XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(g_aim_space[h], g_space, display_time, &loc)) &&
            (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
            (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            g_hp[h].valid = 1;
            g_hp[h].pos = v3make(loc.pose.position.x, loc.pose.position.y, loc.pose.position.z);
            g_hp[h].ax = quat_rotate(loc.pose.orientation, v3make(1, 0, 0));
            g_hp[h].ay = quat_rotate(loc.pose.orientation, v3make(0, 1, 0));
            g_hp[h].az = quat_rotate(loc.pose.orientation, v3make(0, 0, 1));
        }
        g_gp[h].valid = 0;
        XrSpaceLocation gl2 = {XR_TYPE_SPACE_LOCATION};
        if (XR_SUCCEEDED(xrLocateSpace(g_grip_space[h], g_space, display_time, &gl2)) &&
            (gl2.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
            (gl2.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT)) {
            g_gp[h].valid = 1;
            g_gp[h].pos = v3make(gl2.pose.position.x, gl2.pose.position.y, gl2.pose.position.z);
            g_gp[h].ax = quat_rotate(gl2.pose.orientation, v3make(1, 0, 0));
            g_gp[h].ay = quat_rotate(gl2.pose.orientation, v3make(0, 1, 0));
            g_gp[h].az = quat_rotate(gl2.pose.orientation, v3make(0, 0, 1));
        }
    }

    v3 head = v3make((views[0].pose.position.x + views[1].pose.position.x) * 0.5f,
                     (views[0].pose.position.y + views[1].pose.position.y) * 0.5f,
                     (views[0].pose.position.z + views[1].pose.position.z) * 0.5f);

    if (g_tut_changed) {  // the guide opened or closed: its panel goes back to its own place
        g_tut_changed = 0;
        g_set_user = 0;
    }

    // the stations hover over the player's right shoulder: the Poke Ball on top, the controllers just below and outside it.
    // They follow the head's position slowly (lean and they come along) but do not turn with it.
    if (g_have_base) {
        if (g_body_gen != g_base_gen) {
            g_body = g_head;
            g_body_gen = g_base_gen;
        } else {
            g_body = v3add(v3mul(g_body, 0.97f), v3mul(head, 0.03f));
        }
        v3 right = psi_x(), back = psi_z();
        g_stn[0] = v3add(g_body, v3add(v3mul(right, 0.24f), v3add(v3make(0, -0.19f, 0), v3mul(back, 0.07f))));
        g_stn[1] = v3add(g_body, v3add(v3mul(right, 0.36f), v3add(v3make(0, -0.36f, 0), v3mul(back, 0.10f))));
        for (int h = 0; h < 2; h++) {
            if (!g_hp[h].valid) continue;
            v3 c = hand_centre(h);
            float dB = sqrtf(v3dot(v3sub(c, g_stn[0]), v3sub(c, g_stn[0])));
            float dC = sqrtf(v3dot(v3sub(c, g_stn[1]), v3sub(c, g_stn[1])));
            if (dB > ZONE_R * 1.7f && dC > ZONE_R * 1.7f) g_armed[h] = 1;
            if (g_armed[h]) {
                if (dB < ZONE_R) {         // into the Poke Ball's zone: take it (or, if this hand has it, put it back)
                    g_hold = g_hold == h ? -1 : h;
                    g_armed[h] = 0;
                    buzz(h, 0.5f, 0.08f);
                } else if (dC < ZONE_R && g_hold == h) {  // into the controllers' zone: put the ball back
                    g_hold = -1;
                    g_armed[h] = 0;
                    buzz(h, 0.35f, 0.06f);
                }
            }
        }
    }
    for (int s = 0; s < 2; s++) {  // how near the nearest hand is, for the zone's glow
        float best = 0;
        for (int h = 0; h < 2; h++) {
            if (!g_hp[h].valid || !g_have_base) continue;
            v3 c = hand_centre(h);
            float dd = sqrtf(v3dot(v3sub(c, g_stn[s]), v3sub(c, g_stn[s])));
            float t = 1.0f - (dd - ZONE_R) / 0.25f;
            if (t > best) best = t < 0 ? 0 : t > 1 ? 1 : t;
        }
        g_near_t[s] = best;
    }
    int ph = g_hold;  // the pointer hand, or -1

    // gamepad: standard layout. Right hand A/B are the pad's A/B, left hand X/Y are X/Y.
    float lx, ly, rx, ry;
    get_stick(0, &lx, &ly);
    get_stick(1, &rx, &ry);
    memset(g_in, 0, sizeof g_in);
    g_in[0] = get_bool(a_primary, 1);
    g_in[1] = get_bool(a_secondary, 1);
    g_in[2] = get_bool(a_primary, 0);
    g_in[3] = get_bool(a_secondary, 0);
    g_in[4] = get_float(a_squeeze, 0) > 0.5f ? 1.0f : 0.0f;
    g_in[5] = get_float(a_squeeze, 1) > 0.5f ? 1.0f : 0.0f;
    g_in[6] = get_float(a_trigger, 0);
    g_in[7] = get_float(a_trigger, 1);
    g_in[9] = get_bool(a_menu, -1);
    g_in[10] = get_bool(a_stickclick, 0);
    g_in[11] = get_bool(a_stickclick, 1);
    g_in[17] = lx;
    g_in[18] = -ly;  // pad: up is negative
    g_in[19] = rx;
    g_in[20] = -ry;
    g_in[24] = ph == 0 ? g_in[6] : g_in[7];  // the pointer hand's trigger
    g_in[25] = ph == 0 ? ly : ry;            // and its stick, which scrolls
    g_in[26] = -1;
    g_in[27] = (float) ph;
    g_in[28] = ph == 0 ? g_in[2] : g_in[0];
    for (int h = 0; h < 2; h++) {  // for the controllers on screen
        float sx, sy;
        get_stick(h, &sx, &sy);
        g_inv[h][0] = get_float(a_trigger, h);
        g_inv[h][1] = get_float(a_squeeze, h);
        g_inv[h][2] = get_bool(a_primary, h);
        g_inv[h][3] = get_bool(a_secondary, h);
        g_inv[h][4] = get_bool(a_stickclick, h);
        g_inv[h][5] = sx;
        g_inv[h][6] = -sy;  // the model's up/down axis runs the other way
    }

    // the menu panel floats on the player's right, a little below eye level, turned towards the head; it is worked with the laser
    g_wr_valid = g_have_base;
    if (g_wr_valid && !g_wr_user) {
        float th = 0.90f, dist = 1.15f;
        v3 dir = v3add(v3mul(psi_x(), sinf(th)), v3mul(psi_z(), -cosf(th)));
        g_wr_p = v3add(g_head, v3mul(dir, dist));
        g_wr_p.y = g_head.y - 0.56f;  // low, so it stays clear of the settings panel
        g_wr_z = v3norm(v3make(g_head.x - g_wr_p.x, 0, g_head.z - g_wr_p.z));
        g_wr_x = v3norm(v3cross(v3make(0, 1, 0), g_wr_z));
        g_wr_y = v3cross(g_wr_z, g_wr_x);
        g_wr_pose.orientation = quat_from_basis(g_wr_x, g_wr_y, g_wr_z);
        g_wr_pose.position.x = g_wr_p.x;
        g_wr_pose.position.y = g_wr_p.y;
        g_wr_pose.position.z = g_wr_p.z;
    }

    // the settings panel: off to the right of the screen (further out for a wider screen), turned toward the head;
    // while the setup guide is showing it is right in front of the player instead
    if (g_have_base && !g_set_user) {
        v3 right, back;
        if (g_tut) {
            float th = 0.30f, rr = 1.40f;
            right = v3mul(psi_x(), rr * sinf(th));
            back = v3mul(psi_z(), -rr * cosf(th));
            g_set_p = v3add(g_head, v3add(right, back));
            g_set_p.y = g_head.y - 0.02f;
        } else {
            float th = fminf(g_scr_angle * 0.5f + 0.30f, 1.45f), rr = 2.7f;
            right = v3mul(psi_x(), rr * sinf(th));
            back = v3mul(psi_z(), -rr * cosf(th));
            g_set_p = v3add(g_scr_c, v3add(right, back));
            g_set_p.y = g_scr_c.y + 0.02f;
        }
        g_set_n = v3norm(v3make((g_tut ? g_head.x : g_scr_c.x) - g_set_p.x, 0, (g_tut ? g_head.z : g_scr_c.z) - g_set_p.z));
        g_set_x = v3norm(v3cross(v3make(0, 1, 0), g_set_n));
        g_set_y = v3cross(g_set_n, g_set_x);
        g_set_pose.orientation = quat_from_basis(g_set_x, g_set_y, g_set_n);
        g_set_pose.position.x = g_set_p.x;
        g_set_pose.position.y = g_set_p.y;
        g_set_pose.position.z = g_set_p.z;
    }

    // the pointer ray, from the Poke Ball's button in the hand that holds it, against the keyboard, settings, menu and screen
    g_cursor_on = 0;
    g_ray_len = 3.0f;
    g_ray_o = v3make(0, 0, 0);
    g_ray_panel = 0;
    if (ph < 0 || !g_hp[ph].valid) { drag_panel = 0; prev_trig = 0; }
    if (ph >= 0 && g_hp[ph].valid && g_have_base) {
        v3 bc, o;
        ball_pose(ph, &bc, &o);  // the ray starts at the button of the ball in the hand
        g_ray_o = o;
        v3 d = v3norm(v3mul(g_hp[ph].az, -1.0f));
        float t, u, v;
        if (g_ui_kb && hit_quad(o, d, g_kb_p, g_kb_x, g_kb_y, g_kb_n, KB_WIDTH, KB_WIDTH * KB_H / KB_W, &t, &u, &v)) {
            g_in[21] = 2; g_in[22] = u; g_in[23] = v;
            g_ray_len = t;
        } else if (g_ui_set && hit_quad(o, d, g_set_p, g_set_x, g_set_y, g_set_n, SET_WIDTH, SET_WIDTH * SET_H / SET_W, &t, &u, &v)) {
            g_in[21] = 3; g_in[22] = u; g_in[23] = v;
            g_ray_len = t;
        } else if (g_wr_valid && hit_quad(o, d, g_wr_p, g_wr_x, g_wr_y, g_wr_z, WR_SIZE_W, WR_SIZE_H, &t, &u, &v)) {
            g_in[21] = 4; g_in[22] = u; g_in[23] = v;
            g_ray_len = t;
        } else if (hit_screen(o, d, &t, &u, &v)) {
            g_in[21] = 1; g_in[22] = u; g_in[23] = v;
            g_ray_len = t;
            g_cursor_on = 1;
            g_cursor_u = u;
            g_cursor_v = v;
        }

        g_ray_panel = g_in[21] >= 2.0f;

        // dragging a panel: hold the trigger on its handle (the settings/guide panel's top bar, the menu's bottom strip) and
        // move the hand; the panel follows the laser and keeps facing the player. Recenter puts it back.
        static float drag_t, drag_lx, drag_ly;
        int trig = g_in[24] > 0.6f || g_in[28] > 0.5f;
        if (drag_panel) {
            if (!trig) {
                drag_panel = 0;
            } else {
                v3 q = v3add(o, v3mul(d, drag_t));
                v3 n = v3norm(v3make(head.x - q.x, 0, head.z - q.z));
                v3 x = v3norm(v3cross(v3make(0, 1, 0), n)), y = v3cross(n, x);
                v3 c = v3sub(q, v3add(v3mul(x, drag_lx), v3mul(y, drag_ly)));
                v3 off = v3sub(c, head);
                float len = sqrtf(off.x * off.x + off.z * off.z);
                if (len > 4.0f) { c = v3add(head, v3make(off.x * 4.0f / len, off.y, off.z * 4.0f / len)); }
                if (len < 0.6f && len > 0.001f) { c = v3add(head, v3make(off.x * 0.6f / len, off.y, off.z * 0.6f / len)); }
                XrPosef pose;
                pose.orientation = quat_from_basis(x, y, n);
                pose.position.x = c.x; pose.position.y = c.y; pose.position.z = c.z;
                if (drag_panel == 3) {
                    g_set_p = c; g_set_x = x; g_set_y = y; g_set_n = n; g_set_pose = pose; g_set_user = 1;
                } else {
                    g_wr_p = c; g_wr_x = x; g_wr_y = y; g_wr_z = n; g_wr_pose = pose; g_wr_user = 1;
                }
            }
            g_in[21] = 0;  // the panel is being moved: nothing under the laser gets clicked
            g_ray_panel = 1;
        } else if (trig && !prev_trig && (g_in[21] == 3 || g_in[21] == 4)) {
            int is_set = g_in[21] == 3;
            float u2 = g_in[22], v2 = g_in[23];
            if (is_set ? v2 < 90.0f / SET_H : v2 > 570.0f / WR_H) {
                drag_panel = (int) g_in[21];
                drag_t = g_ray_len;
                drag_lx = (u2 - 0.5f) * (is_set ? SET_WIDTH : WR_SIZE_W);
                drag_ly = (0.5f - v2) * (is_set ? SET_WIDTH * SET_H / SET_W : WR_SIZE_H);
                g_in[21] = 0;
                buzz(ph, 0.3f, 0.04f);
            }
        }
        prev_trig = trig;
    }
}

static void send_input(void) {
    JNIEnv *env = g_env;
    (*env)->SetFloatArrayRegion(env, g_in_arr, 0, 32, g_in);
    (*env)->CallStaticVoidMethod(env, g_cls, m_input, g_in_arr);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
    }
}

// ---- drawing ----------------------------------------------------------------------------------------------------

static long g_screen_frames;  // pictures received from the WebView, for the log
static jlong g_last_stamp;

static void upload_panel(int id, chain_t *c, unsigned char *px) {
    pthread_mutex_lock(&g_panel_lock);
    if (g_panel_dirty[id]) {
        uint32_t idx;
        if (chain_acquire(c, &idx)) {
            glBindTexture(GL_TEXTURE_2D, c->img[idx].image);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, c->w, c->h, GL_RGBA, GL_UNSIGNED_BYTE, px);
            glBindTexture(GL_TEXTURE_2D, 0);
            chain_release(c);
            g_panel_dirty[id] = 0;
        }
    }
    pthread_mutex_unlock(&g_panel_lock);
}

// takes the newest picture from the WebView and puts it on the screen's swapchain image
static void blit_screen(void) {
    JNIEnv *env = g_env;
    (*env)->CallVoidMethod(env, g_st, m_update);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    jlong stamp = (*env)->CallLongMethod(env, g_st, m_stamp);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->CallVoidMethod(env, g_st, m_matrix, g_mat_arr);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
    (*env)->GetFloatArrayRegion(env, g_mat_arr, 0, 16, g_st_mat);

    static int last_cursor_on;
    static float last_cu, last_cv, last_b = -1, last_c = -1;
    int changed = stamp != g_last_stamp || g_cursor_on != last_cursor_on || g_bright != last_b || g_contrast != last_c ||
                  (g_cursor_on && (g_cursor_u != last_cu || g_cursor_v != last_cv));
    last_b = g_bright;
    last_c = g_contrast;
    if (!changed && g_screen.ready) return;
    if (stamp != g_last_stamp) {
        g_screen_frames++;
        int next = 1 - g_small_cur;
        glBindFramebuffer(GL_FRAMEBUFFER, g_small_fbo[next]);
        glViewport(0, 0, SMALL_W, SMALL_H);
        glDisable(GL_DEPTH_TEST);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glUseProgram(g_avg);
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, g_small_tex[g_small_cur]);
        glUniform1i(u_avg_prev, 1);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, g_ext_tex);
        glUniform1i(u_avg_tex, 0);
        glUniformMatrix4fv(u_avg_st, 1, GL_FALSE, g_st_mat);
        glUniform2f(u_avg_cell, 1.0f / SMALL_W, 1.0f / SMALL_H);
        glUniform1f(u_avg_mix, 0.15f);
        glBindVertexArray(g_vao_empty);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        g_small_cur = next;
    }
    g_last_stamp = stamp;
    last_cursor_on = g_cursor_on;
    last_cu = g_cursor_u;
    last_cv = g_cursor_v;

    uint32_t idx;
    if (!chain_acquire(&g_screen, &idx)) return;
    glBindFramebuffer(GL_FRAMEBUFFER, g_screen.fbo[idx]);
    int sw = g_sw, sh = g_sh;
    glViewport(0, 0, sw, sh);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glUseProgram(g_blit);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, g_ext_tex);
    glUniform1i(u_blit_tex, 0);
    glUniformMatrix4fv(u_blit_st, 1, GL_FALSE, g_st_mat);
    glUniform4f(u_blit_cursor, g_cursor_u, 1.0f - g_cursor_v, 0.011f, g_cursor_on ? 1.0f : 0.0f);
    glUniform1f(u_blit_srgb, g_srgb ? 1.0f : 0.0f);
    glUniform1f(u_blit_aspect, (float) sw / sh);
    glUniform2f(u_blit_bc, g_bright, g_contrast);
    glBindVertexArray(g_vao_empty);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    chain_release(&g_screen);
}

static void draw_box(mat4 vp, v3 c, v3 ax, v3 ay, v3 az, v3 size, float r, float g, float b) {
    mat4 m = m4_basis(c, v3mul(ax, size.x), v3mul(ay, size.y), v3mul(az, size.z));
    mat4 mvp = m4_mul(vp, m);
    glUniformMatrix4fv(u_flat_mvp, 1, GL_FALSE, mvp.m);
    glUniform4f(u_flat_color, r, g, b, 1.0f);
    glDrawArrays(GL_TRIANGLES, 0, 36);
}

/** New room pictures from Java become textures (on the VR thread, where the GL context is). */
static void room_upload(void) {
    pthread_mutex_lock(&g_room_lock);
    for (int h = 0; h < 2; h++) {  // new controller models
        ctlmodel_t *m = &g_cmod[h];
        if (!m->dirty) continue;
        m->dirty = 0;
        if (m->verts && m->count > 0 && m->tex) {
            if (!m->vao) {
                glGenVertexArrays(1, &m->vao);
                glGenBuffers(1, &m->vbo);
                glGenTextures(1, &m->texid);
            }
            glBindVertexArray(m->vao);
            glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) m->count * 36, m->verts, GL_STATIC_DRAW);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, (void *) 0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 36, (void *) 12);
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 36, (void *) 24);
            glEnableVertexAttribArray(3);
            glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, 36, (void *) 32);
            glBindVertexArray(0);
            glBindTexture(GL_TEXTURE_2D, m->texid);
            glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m->tw, m->th, 0, GL_RGBA, GL_UNSIGNED_BYTE, m->tex);
            glGenerateMipmap(GL_TEXTURE_2D);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            glBindTexture(GL_TEXTURE_2D, 0);
            m->ready = 1;
            vlog("controller model %d: %d corners, %dx%d texture", h, m->count, m->tw, m->th);
        } else {
            m->ready = 0;
        }
        free(m->verts);
        free(m->tex);
        m->verts = NULL;
        m->tex = NULL;
    }
    for (int s = 0; s < ROOM_SLOTS; s++) {
        if (!g_room_pdirty[s]) continue;
        g_room_pdirty[s] = 0;
        int w = g_room_pw[s], h = g_room_ph[s];
        if (w > 0 && h > 0 && g_room_pend[s]) {
            if (!g_room_tex[s]) glGenTextures(1, &g_room_tex[s]);
            glBindTexture(GL_TEXTURE_2D, g_room_tex[s]);
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_room_pend[s]);
            if (s == 4) {  // the props' sprite sheet: crisp pixels up close
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            } else if (s < 2) {  // the floor tiles: repeat, crisp up close, smooth far away
                glGenerateMipmap(GL_TEXTURE_2D);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_REPEAT);
            } else {  // the mountain strips wrap all the way round
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
                glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            }
            g_room_has[s] = 1.0f;
        } else {
            g_room_has[s] = 0.0f;
        }
        free(g_room_pend[s]);
        g_room_pend[s] = NULL;
    }
    if (g_model_pend_dirty) {  // new landmark models
        g_model_pend_dirty = 0;
        if (!g_model_vao) {
            glGenVertexArrays(1, &g_model_vao);
            glGenBuffers(1, &g_model_vbo);
            glBindVertexArray(g_model_vao);
            glBindBuffer(GL_ARRAY_BUFFER, g_model_vbo);
            glEnableVertexAttribArray(0);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 36, (void *) 0);
            glEnableVertexAttribArray(1);
            glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 36, (void *) 12);
            glEnableVertexAttribArray(2);
            glVertexAttribPointer(2, 3, GL_FLOAT, GL_FALSE, 36, (void *) 24);
        }
        glBindVertexArray(g_model_vao);
        glBindBuffer(GL_ARRAY_BUFFER, g_model_vbo);
        if (g_model_pend && g_model_pend_n > 0) {
            glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) g_model_pend_n * 36, g_model_pend, GL_STATIC_DRAW);
            g_model_count = g_model_pend_count;
        } else {
            g_model_count = 0;
        }
        glBindVertexArray(0);
        free(g_model_pend);
        g_model_pend = NULL;
    }
    pthread_mutex_unlock(&g_room_lock);
}

/** The sky, mountains and floor, drawn first into an eye's picture. */
static void draw_room(const XrView *view) {
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(g_room);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_small_tex[g_small_cur]);
    glUniform1i(glGetUniformLocation(g_room, "uSmall"), 0);
    glUniform1f(glGetUniformLocation(g_room, "uGrid"), g_room_lobby ? 1.0f : 0.0f);
    static const char *names[4] = {"uGround", "uPath", "uFar", "uNear"};
    for (int s = 0; s < 4; s++) {
        glActiveTexture(GL_TEXTURE1 + s);
        glBindTexture(GL_TEXTURE_2D, g_room_tex[s] ? g_room_tex[s] : g_small_tex[g_small_cur]);
        glUniform1i(glGetUniformLocation(g_room, names[s]), 1 + s);
    }
    glActiveTexture(GL_TEXTURE0);

    XrFovf f = view->fov;
    glUniform4f(glGetUniformLocation(g_room, "uTan"), tanf(f.angleLeft), tanf(f.angleRight), tanf(f.angleDown), tanf(f.angleUp));
    v3 rx = quat_rotate(view->pose.orientation, v3make(1, 0, 0));
    v3 ry = quat_rotate(view->pose.orientation, v3make(0, 1, 0));
    v3 rz = quat_rotate(view->pose.orientation, v3make(0, 0, 1));
    float rot[9] = {rx.x, rx.y, rx.z, ry.x, ry.y, ry.z, rz.x, rz.y, rz.z};
    glUniformMatrix3fv(glGetUniformLocation(g_room, "uRot"), 1, GL_FALSE, rot);
    glUniform3f(glGetUniformLocation(g_room, "uCam"), view->pose.position.x, view->pose.position.y, view->pose.position.z);
    glUniform1f(glGetUniformLocation(g_room, "uFloorY"), g_floor.y);
    glUniform3fv(glGetUniformLocation(g_room, "uTop"), 1, g_room_col);
    glUniform3fv(glGetUniformLocation(g_room, "uHor"), 1, g_room_col + 3);
    glUniform3fv(glGetUniformLocation(g_room, "uFloorCol"), 1, g_room_col + 6);
    glUniform1f(glGetUniformLocation(g_room, "uAmb"), g_room_amb);
    glUniform1f(glGetUniformLocation(g_room, "uSrgb"), g_srgb ? 1.0f : 0.0f);
    glUniform4f(glGetUniformLocation(g_room, "uHas"), g_room_has[0], g_room_has[1], g_room_has[2], g_room_has[3]);
    v3 ax = psi_x(), az = psi_z();
    v3 light = v3sub(g_scr_c, v3mul(az, SCR_RADIUS));
    glUniform3f(glGetUniformLocation(g_room, "uOrg"), g_scr_c.x, g_scr_c.y, g_scr_c.z);
    glUniform3f(glGetUniformLocation(g_room, "uAx"), ax.x, ax.y, ax.z);
    glUniform3f(glGetUniformLocation(g_room, "uAz"), az.x, az.y, az.z);
    glUniform3f(glGetUniformLocation(g_room, "uLight"), light.x, light.y, light.z);
    glUniform1f(glGetUniformLocation(g_room, "uTurn"), g_psi / 6.2831853f);  // the best part of the mountains faces the screen
    glBindVertexArray(g_vao_empty);
    glDrawArrays(GL_TRIANGLES, 0, 3);
}

/** The scattered trees, landmarks, items and pokemon (they need the depth buffer, since they overlap each other). */
static void draw_props(mat4 vp, const XrView *view) {
    if (g_room_has[4] < 0.5f) return;
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(g_prop);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_small_tex[g_small_cur]);
    glUniform1i(glGetUniformLocation(g_prop, "uSmall"), 0);
    glActiveTexture(GL_TEXTURE5);
    glBindTexture(GL_TEXTURE_2D, g_room_tex[4]);
    glUniform1i(glGetUniformLocation(g_prop, "uTex"), 5);
    glActiveTexture(GL_TEXTURE0);
    glUniformMatrix4fv(glGetUniformLocation(g_prop, "uVP"), 1, GL_FALSE, vp.m);
    glUniform3f(glGetUniformLocation(g_prop, "uCam"), view->pose.position.x, view->pose.position.y, view->pose.position.z);
    glUniform1f(glGetUniformLocation(g_prop, "uFloorY"), g_floor.y);
    glUniform3fv(glGetUniformLocation(g_prop, "uHor"), 1, g_room_col + 3);
    glUniform1f(glGetUniformLocation(g_prop, "uAmb"), g_room_amb);
    glUniform1f(glGetUniformLocation(g_prop, "uSrgb"), g_srgb ? 1.0f : 0.0f);
    glUniform1f(glGetUniformLocation(g_prop, "uTime"), (float) fmod(now_s(), 3600.0));
    glUniform1f(glGetUniformLocation(g_prop, "uLift"), g_room_lobby ? 2.2f : 0.0f);
    v3 ax = psi_x(), az = psi_z();
    glUniform3f(glGetUniformLocation(g_prop, "uOrg"), g_scr_c.x, g_scr_c.y, g_scr_c.z);
    glUniform3f(glGetUniformLocation(g_prop, "uAx"), ax.x, ax.y, ax.z);
    glUniform3f(glGetUniformLocation(g_prop, "uAz"), az.x, az.y, az.z);
    pthread_mutex_lock(&g_room_lock);
    glUniform4fv(glGetUniformLocation(g_prop, "uRect"), PROP_MAX, g_prop_rect);
    glUniform1fv(glGetUniformLocation(g_prop, "uFr"), PROP_MAX, g_prop_fr);
    glUniform2iv(glGetUniformLocation(g_prop, "uKr"), 5, g_prop_kr);
    glUniform2f(glGetUniformLocation(g_prop, "uAtlasSize"), (float) g_prop_atlas_w, (float) g_prop_atlas_h);
    pthread_mutex_unlock(&g_room_lock);
    glBindVertexArray(g_vao_empty);
    glDrawArrays(GL_TRIANGLES, 0, 6 * PROP_COUNT);
}

/** The room's landmark buildings, standing to either side of the screen. */
static void draw_models(mat4 vp, const XrView *view) {
    if (g_model_count <= 0 || !g_model) return;
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glUseProgram(g_model);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, g_small_tex[g_small_cur]);
    glUniform1i(glGetUniformLocation(g_model, "uSmall"), 0);
    glUniformMatrix4fv(glGetUniformLocation(g_model, "uVP"), 1, GL_FALSE, vp.m);
    glUniform3f(glGetUniformLocation(g_model, "uCam"), view->pose.position.x, view->pose.position.y, view->pose.position.z);
    glUniform1f(glGetUniformLocation(g_model, "uFloorY"), g_floor.y);
    glUniform3fv(glGetUniformLocation(g_model, "uHor"), 1, g_room_col + 3);
    glUniform1f(glGetUniformLocation(g_model, "uAmb"), g_room_amb);
    glUniform1f(glGetUniformLocation(g_model, "uSrgb"), g_srgb ? 1.0f : 0.0f);
    v3 ax = psi_x(), az = psi_z();
    glUniform3f(glGetUniformLocation(g_model, "uOrg"), g_scr_c.x, g_scr_c.y, g_scr_c.z);
    glUniform3f(glGetUniformLocation(g_model, "uAx"), ax.x, ax.y, ax.z);
    glUniform3f(glGetUniformLocation(g_model, "uAz"), az.x, az.y, az.z);
    GLint spot = glGetUniformLocation(g_model, "uSpot");
    glBindVertexArray(g_model_vao);
    for (int i = 0; i < g_model_count; i++) {
        glUniform3f(spot, g_model_place[i * 3], g_model_place[i * 3 + 1], g_model_place[i * 3 + 2]);
        glDrawArrays(GL_TRIANGLES, g_model_ranges[i * 2], g_model_ranges[i * 2 + 1]);
    }
    glBindVertexArray(0);
}

static float ambient_now(int room) { return room ? g_room_amb : 0.6f; }

/** A sphere (the ball program must be in use and its vertices bound). kind 0 is the Poke Ball, 2 a faint bubble. */
static void draw_ball_at(mat4 vp, v3 c, v3 ax, v3 ay, v3 az, float r, float kind, v3 tint, float alpha) {
    mat4 m = m4_basis(c, v3mul(ax, r), v3mul(ay, r), v3mul(az, r));
    mat4 mvp = m4_mul(vp, m);
    float rot[9] = {ax.x, ax.y, ax.z, ay.x, ay.y, ay.z, az.x, az.y, az.z};
    glUniformMatrix4fv(glGetUniformLocation(g_ball, "uMVP"), 1, GL_FALSE, mvp.m);
    glUniformMatrix3fv(glGetUniformLocation(g_ball, "uRot"), 1, GL_FALSE, rot);
    glUniform1f(glGetUniformLocation(g_ball, "uKind"), kind);
    glUniform3f(glGetUniformLocation(g_ball, "uTint"), tint.x, tint.y, tint.z);
    glUniform1f(glGetUniformLocation(g_ball, "uAlpha"), alpha);
    if (kind < 1.5f) skin_uniforms(g_ball);
    glDrawArrays(GL_TRIANGLES, 0, g_ball_verts);
}

/** A Touch controller at a pose given by its axes (the model's own -Z is the way it points). */
static void draw_controller_at(mat4 vp, v3 o, v3 ax, v3 ay, v3 az) {
    mat4 mvp = m4_mul(vp, m4_basis(o, ax, ay, az));
    float rot[9] = {ax.x, ax.y, ax.z, ay.x, ay.y, ay.z, az.x, az.y, az.z};
    glUniformMatrix4fv(glGetUniformLocation(g_ctl, "uMVP"), 1, GL_FALSE, mvp.m);
    glUniformMatrix3fv(glGetUniformLocation(g_ctl, "uRot"), 1, GL_FALSE, rot);
    glDrawArrays(GL_TRIANGLES, 0, g_ctl_verts);
}

/** The real Quest controller model for a hand (grip pose), if Java gave us one; returns 0 when there is none. */
static int draw_real_controller(mat4 vp, int h, v3 o, v3 ax, v3 ay, v3 az, int room) {
    ctlmodel_t *m = &g_cmod[h];
    if (!m->ready) return 0;
    glUseProgram(g_ctl2);
    mat4 mvp = m4_mul(vp, m4_basis(o, ax, ay, az));
    float rot[9] = {ax.x, ax.y, ax.z, ay.x, ay.y, ay.z, az.x, az.y, az.z};
    glUniformMatrix4fv(glGetUniformLocation(g_ctl2, "uMVP"), 1, GL_FALSE, mvp.m);
    glUniformMatrix3fv(glGetUniformLocation(g_ctl2, "uRot"), 1, GL_FALSE, rot);
    glUniform1f(glGetUniformLocation(g_ctl2, "uSrgb"), g_srgb ? 1.0f : 0.0f);
    glUniform1f(glGetUniformLocation(g_ctl2, "uAmb"), ambient_now(room));
    glUniform4f(glGetUniformLocation(g_ctl2, "uPlate"), m->head[0], m->head[1], m->head[2], m->head[3]);
    glUniform3f(glGetUniformLocation(g_ctl2, "uStick"), m->head[4], m->head[5], m->head[6]);
    glUniform3f(glGetUniformLocation(g_ctl2, "uNorm"), m->head[8], m->head[9], m->head[10]);
    skin_uniforms(g_ctl2);
    {   // how the buttons, stick, trigger and grip are being pressed right now
        float piv[15], aa[20], tr[15], val[5];
        for (int s = 0; s < 5; s++) {
            const float *q = m->head + 12 + 10 * s;
            piv[s * 3] = q[0]; piv[s * 3 + 1] = q[1]; piv[s * 3 + 2] = q[2];
            aa[s * 4] = q[3]; aa[s * 4 + 1] = q[4]; aa[s * 4 + 2] = q[5]; aa[s * 4 + 3] = q[6];
            tr[s * 3] = q[7]; tr[s * 3 + 1] = q[8]; tr[s * 3 + 2] = q[9];
        }
        const float *iv = g_inv[h];  // trigger, squeeze, A/X, B/Y, stick click, stick x, stick y
        val[0] = iv[4]; val[1] = iv[0]; val[2] = iv[1]; val[3] = iv[2]; val[4] = iv[3];
        glUniform3fv(glGetUniformLocation(g_ctl2, "uPiv"), 5, piv);
        glUniform4fv(glGetUniformLocation(g_ctl2, "uAA"), 5, aa);
        glUniform3fv(glGetUniformLocation(g_ctl2, "uTr"), 5, tr);
        glUniform1fv(glGetUniformLocation(g_ctl2, "uVal"), 5, val);
        glUniform3f(glGetUniformLocation(g_ctl2, "uTX"), m->head[62], m->head[63], m->head[64]);
        glUniform3f(glGetUniformLocation(g_ctl2, "uTY"), m->head[65], m->head[66], m->head[67]);
        glUniform2f(glGetUniformLocation(g_ctl2, "uTA"), m->head[68], m->head[69]);
        glUniform2f(glGetUniformLocation(g_ctl2, "uTilt"), iv[5], iv[6]);
    }
    glUniform1i(glGetUniformLocation(g_ctl2, "uTex"), 0);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, m->texid);
    glBindVertexArray(m->vao);
    glDrawArrays(GL_TRIANGLES, 0, m->count);
    glBindTexture(GL_TEXTURE_2D, 0);
    return 1;
}

/** The hands: a Touch controller with a Poke Ball painted on it in each, except the hand holding the Poke Ball, which also
 *  has the red laser coming out of the ball's button. Drawn into the eye's picture, and again (alone) over the screen. */
static void draw_hands(mat4 vp, int room, int pointer_only) {
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    for (int h = 0; h < 2 && !pointer_only; h++) {
        if (h == g_hold) continue;
        if (g_gp[h].valid && draw_real_controller(vp, h, g_gp[h].pos, g_gp[h].ax, g_gp[h].ay, g_gp[h].az, room)) continue;
        if (!g_hp[h].valid) continue;
        glUseProgram(g_ctl);  // no real model for this hand: the plain built-in controller
        glUniform1f(glGetUniformLocation(g_ctl, "uSrgb"), g_srgb ? 1.0f : 0.0f);
        glUniform1f(glGetUniformLocation(g_ctl, "uAmb"), ambient_now(room));
        glBindVertexArray(g_vao_ctl);
        draw_controller_at(vp, g_hp[h].pos, g_hp[h].ax, g_hp[h].ay, g_hp[h].az);
    }
    if (g_hold >= 0 && g_hp[g_hold].valid) {
        hand_t *p = &g_hp[g_hold];
        v3 bc, tip;
        ball_pose(g_hold, &bc, &tip);  // the ball sits in the palm, its button forward; the laser starts at the button
        glUseProgram(g_ball);
        glUniform1f(glGetUniformLocation(g_ball, "uSrgb"), g_srgb ? 1.0f : 0.0f);
        glUniform1f(glGetUniformLocation(g_ball, "uAmb"), ambient_now(room));
        glBindVertexArray(g_vao_ball);
        draw_ball_at(vp, bc, p->ax, p->ay, p->az, BALL_R, 0.0f, v3make(1, 1, 1), 1.0f);
        // the laser
        glUseProgram(g_flat);
        glUniform1f(u_flat_srgb, g_srgb ? 1.0f : 0.0f);
        glBindVertexArray(g_vao_cyl);
        v3 d = v3norm(v3mul(p->az, -1.0f));
        v3 side = v3norm(v3cross(d, v3make(0, 1, 0)));
        v3 up = v3cross(side, d);
        v3 c = v3add(tip, v3mul(d, g_ray_len * 0.5f));
        glEnable(GL_BLEND);
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
        glDepthMask(GL_FALSE);
        mat4 m = m4_basis(c, v3mul(side, 0.0065f), v3mul(up, 0.0065f), v3mul(d, g_ray_len));
        glUniformMatrix4fv(u_flat_mvp, 1, GL_FALSE, m4_mul(vp, m).m);
        glUniform4f(u_flat_color, 1.0f, 0.15f, 0.12f, 0.22f);
        glDrawArrays(GL_TRIANGLES, 0, CYL_VERTS);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        {   // the bright core, also round
            mat4 mc = m4_basis(c, v3mul(side, 0.0024f), v3mul(up, 0.0024f), v3mul(d, g_ray_len));
            glUniformMatrix4fv(u_flat_mvp, 1, GL_FALSE, m4_mul(vp, mc).m);
            glUniform4f(u_flat_color, 1.0f, 0.12f, 0.10f, 1.0f);
            glDrawArrays(GL_TRIANGLES, 0, CYL_VERTS);
        }
    }
    glBindVertexArray(0);
}

/** The Poke Ball and the Touch controllers on the player's right, each inside a faint bubble that shows the zone to reach into. */
static void draw_stations(mat4 vp, int room) {
    if (!g_have_base) return;
    v3 up = v3make(0, 1, 0), right = psi_x(), back = psi_z();
    double t = now_s();
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    // the Poke Ball waiting for a hand (hidden while a hand has it)
    glUseProgram(g_ball);
    glUniform1f(glGetUniformLocation(g_ball, "uSrgb"), g_srgb ? 1.0f : 0.0f);
    glUniform1f(glGetUniformLocation(g_ball, "uAmb"), ambient_now(room));
    glBindVertexArray(g_vao_ball);
    if (g_hold < 0) {
        v3 c = v3add(g_stn[0], v3make(0, 0.012f * sinf((float) t * 2.2f), 0));
        v3 az = v3norm(v3make(g_head.x - c.x, 0, g_head.z - c.z));  // the button faces the player
        v3 ax = v3norm(v3cross(up, az));
        v3 ay = v3cross(az, ax);
        draw_ball_at(vp, c, ax, ay, az, 0.042f, 0.0f, v3make(1, 1, 1), 1.0f);
    }
    // the Touch controllers, standing side by side
    for (int s = -1; s <= 1; s += 2) {
        int h = s < 0 ? 0 : 1;  // the left controller on the left, the right one on the right
        if (draw_real_controller(vp, h, v3add(g_stn[1], v3mul(right, 0.06f * s)), right, up, back, room)) continue;
        glUseProgram(g_ctl);
        glUniform1f(glGetUniformLocation(g_ctl, "uSrgb"), g_srgb ? 1.0f : 0.0f);
        glUniform1f(glGetUniformLocation(g_ctl, "uAmb"), ambient_now(room));
        glBindVertexArray(g_vao_ctl);
        v3 o = v3add(g_stn[1], v3add(v3mul(right, 0.045f * s), v3add(v3mul(up, 0.04f), v3mul(back, -0.07f))));
        draw_controller_at(vp, o, right, up, back);
    }
    // the zones: a bubble each, stronger as a hand comes near
    glUseProgram(g_ball);
    glBindVertexArray(g_vao_ball);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glDepthMask(GL_FALSE);
    draw_ball_at(vp, g_stn[0], right, up, back, ZONE_R, 2.0f, v3make(1.0f, 0.45f, 0.42f), 0.10f + 0.22f * g_near_t[0]);
    draw_ball_at(vp, g_stn[1], right, up, back, ZONE_R, 2.0f, v3make(0.50f, 0.75f, 1.0f), 0.10f + 0.22f * g_near_t[1]);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

static void render_eye(int eye, const XrView *view) {
    uint32_t idx;
    if (!chain_acquire(&g_eye[eye], &idx)) return;
    glBindFramebuffer(GL_FRAMEBUFFER, g_eye[eye].fbo[idx]);
    glViewport(0, 0, g_view_w, g_view_h);
    glClearColor(0.003f, 0.003f, 0.01f, 1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_CULL_FACE);

    mat4 vp = m4_mul(m4_proj(view->fov, 0.05f, 60.0f), m4_view(view->pose));
    int room = g_room_on && g_have_base;
    if (room) {
        draw_room(view);
        draw_models(vp, view);
        draw_props(vp, view);
    }

    // glow around the screen, in the colours the picture has at its edges
    if (g_have_base && g_screen.ready && g_glow_gain > 0.01f) {
        glDisable(GL_DEPTH_TEST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        glUseProgram(g_glow);
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, g_small_tex[g_small_cur]);
        glUniform1i(u_glow_tex, 0);
        mat4 model = m4_basis(g_scr_c, psi_x(), v3make(0, 1, 0), psi_z());
        mat4 mvp = m4_mul(vp, model);
        glUniformMatrix4fv(u_glow_mvp, 1, GL_FALSE, mvp.m);
        glUniform2f(u_glow_half, SCR_WIDTH * 0.5f, SCR_HEIGHT * 0.5f);
        glUniform1f(u_glow_gain, g_glow_gain);
        glUniform1f(u_glow_margin, GLOW_MARGIN);
        glUniform1f(u_glow_srgb, g_srgb ? 1.0f : 0.0f);
        glBindVertexArray(g_vao_glow);
        glDrawElements(GL_TRIANGLES, g_glow_indices, GL_UNSIGNED_SHORT, (void *) 0);
        glDisable(GL_BLEND);
    }

    glEnable(GL_DEPTH_TEST);
    glUseProgram(g_flat);
    glUniform1f(u_flat_srgb, g_srgb ? 1.0f : 0.0f);
    if (g_have_base && !room) {  // the plain floor grid, when there is no room
        mat4 m = m4_basis(g_floor, v3make(1, 0, 0), v3make(0, 1, 0), v3make(0, 0, 1));
        mat4 mvp = m4_mul(vp, m);
        glUniformMatrix4fv(u_flat_mvp, 1, GL_FALSE, mvp.m);
        glUniform4f(u_flat_color, 0.10f, 0.11f, 0.24f, 1.0f);
        glBindVertexArray(g_vao_lines);
        glDrawArrays(GL_LINES, 0, g_line_verts);
    }

    draw_stations(vp, room);
    if (!(g_hands_over && g_ovl_state == 1)) draw_hands(vp, room, 0);  // otherwise they are drawn over the screen instead

    glBindVertexArray(0);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    chain_release(&g_eye[eye]);
}

/** Only the hands and the laser, on a clear background: a layer shown on top of the screen. */
static void render_overlay(int eye, const XrView *view) {
    uint32_t idx;
    if (!chain_acquire(&g_ovl[eye], &idx)) return;
    glBindFramebuffer(GL_FRAMEBUFFER, g_ovl[eye].fbo[idx]);
    glViewport(0, 0, g_view_w, g_view_h);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDisable(GL_CULL_FACE);
    mat4 vp = m4_mul(m4_proj(view->fov, 0.05f, 60.0f), m4_view(view->pose));
    draw_hands(vp, g_room_on && g_have_base, !g_hands_over);  // all of them, or (screen not to be covered) just the pointer
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    chain_release(&g_ovl[eye]);
}

/** The swapchains for that layer; made the first time they are wanted. */
static void overlay_make(void) {
    g_ovl_state = -1;
    for (int e = 0; e < 2; e++) {
        if (!make_chain(&g_ovl[e], g_view_w, g_view_h, 1)) return;
        for (uint32_t i = 0; i < g_ovl[e].count; i++) {
            glBindFramebuffer(GL_FRAMEBUFFER, g_ovl[e].fbo[i]);
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, g_ovl[e].img[i].image, 0);
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, g_depth[e]);
        }
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    g_ovl_state = 1;
    vlog("hands-over-screen layer made");
}

// ---- the thread -------------------------------------------------------------------------------------------------

static void finish_activity(void) {
    JNIEnv *env = g_env;
    (*env)->CallStaticVoidMethod(env, g_cls, m_exit);
    if ((*env)->ExceptionCheck(env)) (*env)->ExceptionClear(env);
}

static void *vr_thread(void *arg) {
    JNIEnv *env = NULL;
    (*g_vm)->AttachCurrentThread(g_vm, &env, NULL);
    g_env = env;
    if (!egl_setup()) {
        finish_activity();
        return NULL;
    }
    gl_setup();

    // the WebView draws into this SurfaceTexture; it is made here so it belongs to this thread's OpenGL context
    jobject st = (*env)->CallStaticObjectMethod(env, g_cls, m_create, (jint) g_ext_tex, (jint) g_sw, (jint) g_sh);
    if ((*env)->ExceptionCheck(env) || !st) {
        (*env)->ExceptionDescribe(env);
        (*env)->ExceptionClear(env);
        vlog("could not make the screen's SurfaceTexture");
        finish_activity();
        return NULL;
    }
    g_st = (*env)->NewGlobalRef(env, st);
    jclass stc = (*env)->GetObjectClass(env, g_st);
    m_update = (*env)->GetMethodID(env, stc, "updateTexImage", "()V");
    m_stamp = (*env)->GetMethodID(env, stc, "getTimestamp", "()J");
    m_matrix = (*env)->GetMethodID(env, stc, "getTransformMatrix", "([F)V");
    g_in_arr = (*env)->NewGlobalRef(env, (*env)->NewFloatArray(env, 32));
    g_mat_arr = (*env)->NewGlobalRef(env, (*env)->NewFloatArray(env, 16));

    if (!xr_init()) {
        vlog("OpenXR could not start");
        finish_activity();
        return NULL;
    }
    vlog("OpenXR session created");

    int running = 0, exit_now = 0, exit_requested = 0;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    long frames = 0, stat_frames = 0;
    double stat_at = now_s();
    while (!exit_now) {
        if (g_quit && !exit_requested && running) {
            xrRequestExitSession(g_session);
            exit_requested = 1;
        }
        if (g_quit && !running) break;
        XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(g_inst, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                state = ((XrEventDataSessionStateChanged *) &ev)->state;
                vlog("session state %d", (int) state);
                if (state == XR_SESSION_STATE_READY) {
                    XrSessionBeginInfo bi = {XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    if (XR_SUCCEEDED(xrBeginSession(g_session, &bi))) running = 1;
                } else if (state == XR_SESSION_STATE_STOPPING) {
                    xrEndSession(g_session);
                    running = 0;
                } else if (state == XR_SESSION_STATE_EXITING || state == XR_SESSION_STATE_LOSS_PENDING) {
                    exit_now = 1;
                }
            } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                exit_now = 1;
            }
            ev.type = XR_TYPE_EVENT_DATA_BUFFER;
        }
        if (!running) {
            usleep(50000);
            continue;
        }
        XrFrameState fs = {XR_TYPE_FRAME_STATE};
        XrFrameWaitInfo wi = {XR_TYPE_FRAME_WAIT_INFO};
        if (XR_FAILED(xrWaitFrame(g_session, &wi, &fs))) continue;
        XrFrameBeginInfo bi = {XR_TYPE_FRAME_BEGIN_INFO};
        xrBeginFrame(g_session, &bi);

        XrCompositionLayerProjectionView pv[2];
        XrCompositionLayerProjection proj = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerCylinderKHR cyl = {XR_TYPE_COMPOSITION_LAYER_CYLINDER_KHR};
        XrCompositionLayerQuad scr_quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad kb_quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad wr_quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerQuad set_quad = {XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerProjectionView pv2[2];
        XrCompositionLayerProjection proj2 = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        const XrCompositionLayerBaseHeader *layers[8];
        uint32_t layer_count = 0;

        if (fs.shouldRender) {
            XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            XrViewState vs = {XR_TYPE_VIEW_STATE};
            XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
            vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            vli.displayTime = fs.predictedDisplayTime;
            vli.space = g_space;
            uint32_t vc = 0;
            if (XR_SUCCEEDED(xrLocateViews(g_session, &vli, &vs, 2, &vc, views)) &&
                (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) &&
                (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT)) {
                if (!g_have_base || g_recenter || g_recenter_req) {
                    place_base(views);
                    g_recenter = 0;
                    g_recenter_req = 0;
                }
                if ((g_hands_over || g_hold >= 0) && g_ovl_state == 0) overlay_make();
                update_input(fs.predictedDisplayTime, views);
                send_input();
                upload_panel(0, &g_kb, g_panel_px0);
                upload_panel(1, &g_wr, g_panel_px1);
                upload_panel(2, &g_sp, g_panel_px2);
                room_upload();
                if (g_geom_dirty) {  // a new screen size: reshape the glow sheet
                    g_geom_dirty = 0;
                    glow_upload();
                }
                blit_screen();
                for (int e = 0; e < 2; e++) {
                    render_eye(e, &views[e]);
                    memset(&pv[e], 0, sizeof pv[e]);
                    pv[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                    pv[e].pose = views[e].pose;
                    pv[e].fov = views[e].fov;
                    pv[e].subImage.swapchain = g_eye[e].sc;
                    pv[e].subImage.imageRect.extent.width = g_view_w;
                    pv[e].subImage.imageRect.extent.height = g_view_h;
                }
                proj.space = g_space;
                proj.viewCount = 2;
                proj.views = pv;
                layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &proj;

                if (g_screen.ready) {
                    int sw = g_sw, sh = g_sh;
                    if (g_has_cyl) {
                        cyl.space = g_space;
                        cyl.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                        cyl.subImage.swapchain = g_screen.sc;
                        cyl.subImage.imageRect.extent.width = sw;
                        cyl.subImage.imageRect.extent.height = sh;
                        cyl.pose.orientation = quat_yaw(g_psi);
                        cyl.pose.position.x = g_scr_c.x;
                        cyl.pose.position.y = g_scr_c.y;
                        cyl.pose.position.z = g_scr_c.z;
                        cyl.radius = SCR_RADIUS;
                        cyl.centralAngle = SCR_ANGLE;
                        cyl.aspectRatio = (float) sw / sh;
                        layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &cyl;
                    } else {
                        v3 c = v3sub(g_scr_c, v3mul(psi_z(), SCR_RADIUS));
                        scr_quad.space = g_space;
                        scr_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                        scr_quad.subImage.swapchain = g_screen.sc;
                        scr_quad.subImage.imageRect.extent.width = sw;
                        scr_quad.subImage.imageRect.extent.height = sh;
                        scr_quad.pose.orientation = quat_yaw(g_psi);
                        scr_quad.pose.position.x = c.x;
                        scr_quad.pose.position.y = c.y;
                        scr_quad.pose.position.z = c.z;
                        scr_quad.size.width = SCR_WIDTH;
                        scr_quad.size.height = SCR_HEIGHT;
                        layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &scr_quad;
                    }
                }
                if (g_ui_kb && g_kb.ready) {
                    kb_quad.space = g_space;
                    kb_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    kb_quad.subImage.swapchain = g_kb.sc;
                    kb_quad.subImage.imageRect.extent.width = KB_W;
                    kb_quad.subImage.imageRect.extent.height = KB_H;
                    kb_quad.pose = g_kb_pose;
                    kb_quad.size.width = KB_WIDTH;
                    kb_quad.size.height = KB_WIDTH * KB_H / KB_W;
                    layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &kb_quad;
                }
                if (g_ui_set && g_sp.ready) {
                    set_quad.space = g_space;
                    set_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    set_quad.subImage.swapchain = g_sp.sc;
                    set_quad.subImage.imageRect.extent.width = SET_W;
                    set_quad.subImage.imageRect.extent.height = SET_H;
                    set_quad.pose = g_set_pose;
                    set_quad.size.width = SET_WIDTH;
                    set_quad.size.height = SET_WIDTH * SET_H / SET_W;
                    layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &set_quad;
                }
                if (g_wr_valid && g_wr.ready) {
                    wr_quad.space = g_space;
                    wr_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                    wr_quad.subImage.swapchain = g_wr.sc;
                    wr_quad.subImage.imageRect.extent.width = WR_W;
                    wr_quad.subImage.imageRect.extent.height = WR_H;
                    wr_quad.pose = g_wr_pose;
                    wr_quad.size.width = WR_SIZE_W;
                    wr_quad.size.height = WR_SIZE_H;
                    layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &wr_quad;
                }
                // hands and laser on top of everything, screen included; or, with the screen kept clear, just the Poke Ball and
                // its laser (so you always see where you are pointing, on the menus and on the game)
                if ((g_hands_over || g_hold >= 0) && g_ovl_state == 1) {
                    for (int e = 0; e < 2; e++) {
                        render_overlay(e, &views[e]);
                        memset(&pv2[e], 0, sizeof pv2[e]);
                        pv2[e].type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;
                        pv2[e].pose = views[e].pose;
                        pv2[e].fov = views[e].fov;
                        pv2[e].subImage.swapchain = g_ovl[e].sc;
                        pv2[e].subImage.imageRect.extent.width = g_view_w;
                        pv2[e].subImage.imageRect.extent.height = g_view_h;
                    }
                    proj2.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                    proj2.space = g_space;
                    proj2.viewCount = 2;
                    proj2.views = pv2;
                    layers[layer_count++] = (const XrCompositionLayerBaseHeader *) &proj2;
                }
                if (++frames == 1) vlog("first VR frame drawn");
                stat_frames++;
                double t = now_s();
                if (t - stat_at >= 5.0) {
                    vlog("VR frames/s %.1f, web pictures/s %.1f", stat_frames / (t - stat_at), g_screen_frames / (t - stat_at));
                    stat_frames = 0;
                    g_screen_frames = 0;
                    stat_at = t;
                }
            }
        }
        XrFrameEndInfo ei = {XR_TYPE_FRAME_END_INFO};
        ei.displayTime = fs.predictedDisplayTime;
        ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        ei.layerCount = layer_count;
        ei.layers = layers;
        XrResult er = xrEndFrame(g_session, &ei);
        if (XR_FAILED(er)) {
            static int reported;
            if (reported++ < 5) vlog("xrEndFrame failed (%d) with %u layers", (int) er, layer_count);
        }
    }
    vlog("leaving VR");
    finish_activity();
    return NULL;
}

JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeStart(JNIEnv *env, jclass cls, jobject activity) {
    (*env)->GetJavaVM(env, &g_vm);
    g_cls = (*env)->NewGlobalRef(env, cls);
    g_activity = (*env)->NewGlobalRef(env, activity);
    m_create = (*env)->GetStaticMethodID(env, cls, "createScreen", "(III)Landroid/graphics/SurfaceTexture;");
    m_input = (*env)->GetStaticMethodID(env, cls, "onInput", "([F)V");
    m_exit = (*env)->GetStaticMethodID(env, cls, "onExit", "()V");
    g_quit = 0;
    pthread_create(&g_thread, NULL, vr_thread, NULL);
    pthread_detach(g_thread);
}

JNIEXPORT void JNICALL Java_local_pokebonkvr_VrActivity_nativeStop(JNIEnv *env, jclass cls) {
    g_quit = 1;
}


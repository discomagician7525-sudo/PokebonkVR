package local.pokebonkvr;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.Canvas;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.Iterator;
import java.util.List;
import java.util.Map;

import org.json.JSONObject;

/**
 * The themed rooms. Each room is a zone of the game: the sky, a ring of the zone's own mountain pictures, and a floor made
 * of the zone's ground and path tiles. None of the art is inside this app: it is fetched from the game's own site the first
 * time a room is used, and kept on the headset.
 */
final class Rooms {
    static final String BASE = "https://pokebonk.com/assets/";

    /** id, name shown in the settings, then sky top, sky at the horizon and a plain floor colour (red, green, blue each). */
    private static final Object[][] TABLE = {
        {"forest", "Forest", 0.03f, 0.07f, 0.10f, 0.12f, 0.26f, 0.22f, 0.05f, 0.12f, 0.07f},
        {"desert", "Desert", 0.10f, 0.07f, 0.14f, 0.45f, 0.28f, 0.16f, 0.30f, 0.20f, 0.10f},
        {"coast", "Coast", 0.03f, 0.08f, 0.18f, 0.16f, 0.36f, 0.46f, 0.12f, 0.22f, 0.14f},
        {"glacier", "Glacier", 0.04f, 0.09f, 0.17f, 0.30f, 0.42f, 0.52f, 0.20f, 0.28f, 0.34f},
        {"canela", "Canela", 0.08f, 0.03f, 0.03f, 0.50f, 0.17f, 0.06f, 0.14f, 0.12f, 0.08f},
        {"volcano", "Volcano", 0.08f, 0.03f, 0.03f, 0.48f, 0.15f, 0.05f, 0.12f, 0.08f, 0.07f},
        {"cave", "Cave", 0.02f, 0.02f, 0.04f, 0.10f, 0.08f, 0.14f, 0.07f, 0.06f, 0.09f},
        {"encina", "Encina", 0.04f, 0.05f, 0.08f, 0.24f, 0.20f, 0.10f, 0.12f, 0.10f, 0.05f},
        {"iris", "Iris", 0.06f, 0.04f, 0.12f, 0.34f, 0.24f, 0.40f, 0.18f, 0.14f, 0.10f},
        {"furia", "Furia", 0.09f, 0.03f, 0.05f, 0.40f, 0.12f, 0.16f, 0.10f, 0.12f, 0.08f},
        {"plateado", "Plateado", 0.05f, 0.06f, 0.09f, 0.30f, 0.34f, 0.40f, 0.18f, 0.20f, 0.24f},
        {"mumu", "Mumu", 0.06f, 0.04f, 0.10f, 0.38f, 0.22f, 0.36f, 0.16f, 0.10f, 0.16f},
        {"remolino", "Remolino", 0.04f, 0.08f, 0.12f, 0.28f, 0.40f, 0.42f, 0.30f, 0.32f, 0.30f},
        {"arborada", "Arborada", 0.03f, 0.08f, 0.06f, 0.18f, 0.34f, 0.20f, 0.08f, 0.16f, 0.08f},
        {"arrecipolis", "Arrecipolis", 0.03f, 0.07f, 0.14f, 0.14f, 0.34f, 0.50f, 0.12f, 0.20f, 0.20f},
        {"ruins", "Ruins", 0.05f, 0.05f, 0.07f, 0.28f, 0.26f, 0.24f, 0.18f, 0.16f, 0.14f},
        {"daycare", "Daycare", 0.05f, 0.05f, 0.12f, 0.36f, 0.28f, 0.30f, 0.20f, 0.17f, 0.14f},
    };
    private static final Object[] LOBBY = {"lobby", "Lobby", 0.02f, 0.02f, 0.06f, 0.10f, 0.10f, 0.22f, 0.06f, 0.06f, 0.14f};

    static int count() {
        return TABLE.length;
    }

    static String id(int i) {
        return (String) TABLE[i][0];
    }

    static String name(int i) {
        return (String) TABLE[i][1];
    }

    static int indexOf(String id) {
        for (int i = 0; i < TABLE.length; i++) {
            if (TABLE[i][0].equals(id)) {
                return i;
            }
        }
        return -1;
    }

    /** The nine colours for a zone (or the plain lobby look when the id is not a zone). */
    static float[] colours(String id) {
        int i = indexOf(id);
        Object[] row = i >= 0 ? TABLE[i] : LOBBY;
        float[] c = new float[9];
        for (int k = 0; k < 9; k++) {
            c[k] = (Float) row[2 + k];
        }
        return c;
    }

    /** Where each of the four pictures (ground, path, far mountains, near mountains) is on the site, relative to BASE. */
    static String[] files(String id) {
        if ("daycare".equals(id)) {
            return new String[] {"daycare/ground/cobble.png", "daycare/ground/soil.png", null, null};
        }
        if (indexOf(id) < 0) {
            return new String[] {null, null, null, null};
        }
        return new String[] {"env/" + id + "/ground.png", "env/" + id + "/path.png", "env/" + id + "/pano_far.png",
                "env/" + id + "/pano_near.png"};
    }

    /** Per zone, the pokemon standing around it: "id,y,fw,fh,frames" of each one's idle strip in the game's sprite sheet. */
    private static final String[] CREATURES = {
        "forest|1,320,32,40,3;48,384,24,40,2;167,192,24,24,4;253,448,32,40,2;285,192,24,24,5;347,320,40,40,4;415,320,24,40,6;541,320,32,40,4",
        "desert|27,256,32,40,4;104,256,32,40,6;195,320,48,56,7;246,256,24,48,12;322,256,40,40,4;340,384,32,48,10;443,320,24,40,4;551,256,32,32,4",
        "coast|7,256,32,32,8;90,256,24,32,4;138,256,32,32,2;195,320,48,56,7;278,320,32,48,18;341,256,32,32,2;394,320,24,48,8;502,320,24,48,5",
        "glacier|124,320,32,40,4;220,192,24,24,7;225,320,32,40,4;361,256,24,40,4;364,320,40,40,4;582,320,24,32,4;613,320,24,40,11",
        "canela|4,256,32,40,4;58,320,40,48,3;111,256,40,32,3;219,320,32,40,2;247,448,24,56,8;324,256,32,40,4;391,448,32,56,11;529,256,32,40,3",
        "volcano|4,256,32,40,4;77,320,32,40,14;156,192,32,24,5;240,320,24,48,6;304,192,24,32,4;338,384,32,48,6;410,256,24,32,4;525,256,32,40,7",
        "cave|13,320,32,40,4;42,512,40,56,4;95,896,96,104,4;211,256,32,40,7;299,320,32,56,8;337,384,24,48,8;451,256,32,32,4;552,384,40,48,14",
        "encina|10,256,32,32,10;48,384,24,40,2;162,512,40,40,6;206,320,32,24,2;287,256,40,32,2;333,320,32,40,9;414,0,40,56,8;519,256,24,40,5",
        "iris|35,320,32,40,6;102,256,32,40,6;176,320,24,48,6;203,384,32,48,8;298,320,24,32,4;337,384,24,48,8;375,384,40,48,8;528,512,40,56,4",
        "furia|56,448,32,56,5;107,320,48,56,4;237,320,24,56,8;286,384,40,48,12;318,384,32,48,4;434,320,32,48,6;510,320,48,48,1;552,384,40,48,14",
        "plateado|25,320,40,56,6;170,320,32,40,5;180,320,32,48,6;303,320,56,48,13;311,320,24,32,4;403,384,40,48,7;436,320,24,48,10;597,320,24,32,9",
        "mumu|35,320,32,40,6;122,384,32,48,2;176,320,24,48,6;210,320,32,40,2;298,320,24,32,4;354,320,24,56,9;439,384,24,56,8;607,256,24,32,4",
        "remolino|7,256,32,32,8;83,256,24,32,4;140,192,24,24,3;187,448,32,56,15;259,256,24,32,4;333,320,32,40,9;396,320,24,40,5;502,320,24,48,5",
        "arborada|650,256,24,40,6;546,256,24,24,4;451,256,32,32,4;388,256,32,32,8;291,384,40,48,4;268,0,32,32,3;188,320,24,32,2;70,256,32,32,4",
        "arrecipolis|594,384,24,48,8;458,448,32,48,7;370,320,24,40,8;339,256,32,32,6;270,192,24,24,4;183,320,32,40,2;120,256,24,32,4;79,256,24,32,4",
        "ruins|63,384,24,48,6;111,256,40,32,3;201,384,24,40,4;280,256,32,32,2;326,384,32,48,4;374,384,32,40,8;517,320,24,40,6;575,384,32,48,14",
        "daycare|172,384,32,48,4;173,256,24,32,2;174,256,24,24,2;175,256,24,32,4;236,320,24,48,7;238,256,24,40,5;239,384,32,56,4;240,320,24,48,6",
        "lobby|1,320,32,40,3;4,256,32,40,4;7,256,32,32,8;25,320,40,56,6;133,384,24,32,2;152,256,24,48,6;155,256,24,32,2;158,256,32,48,7;252,256,32,40,3;255,256,24,40,5;258,320,24,40,7",
    };

    private static String creatures(String id) {
        for (String line : CREATURES) {
            if (line.startsWith(id + "|")) {
                return line.substring(id.length() + 1);
            }
        }
        return "";
    }

    /** All the props of a room on one picture: the zone's own trees and bushes, items, and the zone's pokemon. */
    static final class Atlas {
        static final int W = 2048, H = 1024;
        ByteBuffer pixels;
        float[] rects;    // x, y, width, height of each sprite's first frame
        float[] frames;   // how many frames it has
        int[] ranges = new int[10];  // for each kind (tall, small, landmark, item, pokemon): first sprite and how many
    }

    private static final String[] LANDMARKS = {"oak", "arch", "hollowlog", "glowshrooms"};
    private static final String[] ITEMS = {"poke-ball", "poke-ball", "great-ball", "ultra-ball", "master-ball", "oran-berry",
            "potion", "stardust", "comet-shard"};

    /** Builds the props picture for a room (downloading what is not on the headset yet). Null if nothing could be built. */
    static Atlas buildAtlas(File dir, String id) {
        List<List<float[]>> kinds = new ArrayList<>();
        for (int k = 0; k < 5; k++) {
            kinds.add(new ArrayList<float[]>());
        }
        Bitmap sheet = Bitmap.createBitmap(Atlas.W, Atlas.H, Bitmap.Config.ARGB_8888);
        Canvas canvas = new Canvas(sheet);
        int y = 0;
        try {
            if (indexOf(id) >= 0 && !"daycare".equals(id)) {  // the zone's own trees, bushes, rocks and landmarks
                File png = fetchFile(dir, "env/" + id + "/atlas.png"), json = fetchFile(dir, "env/" + id + "/atlas.json");
                Bitmap zone = png == null ? null : BitmapFactory.decodeFile(png.getAbsolutePath());
                if (zone != null && json != null) {
                    canvas.drawBitmap(zone, 0, y, null);
                    JSONObject sprites = new JSONObject(new String(readFile(json), "UTF-8")).getJSONObject("sprites");
                    for (Iterator<String> it = sprites.keys(); it.hasNext();) {
                        String name = it.next();
                        JSONObject s = sprites.getJSONObject(name);
                        boolean landmark = name.startsWith("big");
                        for (String l : LANDMARKS) {
                            landmark |= name.equals(l);
                        }
                        int kind = name.startsWith("tree") ? 0 : landmark ? 2 : 1;
                        kinds.get(kind).add(new float[] {s.getInt("x"), y + s.getInt("y"), s.getInt("w"), s.getInt("h"), 1});
                    }
                    y += zone.getHeight() + 2;
                }
            }
            // items: poke balls (twice as likely), the other balls, berry, potion, stardust
            Map<String, float[]> placed = new HashMap<>();
            int x = 0, rowH = 0;
            for (String item : ITEMS) {
                float[] r = placed.get(item);
                if (r == null) {
                    File f = fetchFile(dir, "items/" + item + ".png");
                    Bitmap b = f == null ? null : BitmapFactory.decodeFile(f.getAbsolutePath());
                    if (b == null) {
                        continue;
                    }
                    canvas.drawBitmap(b, x, y, null);
                    r = new float[] {x, y, b.getWidth(), b.getHeight(), 1};
                    placed.put(item, r);
                    x += b.getWidth() + 2;
                    rowH = Math.max(rowH, b.getHeight());
                }
                kinds.get(3).add(r);
            }
            y += rowH + 2;
            // the zone's pokemon: the strip of its idle animation, facing you
            for (String entry : creatures(id).split(";")) {
                String[] p = entry.split(",");
                if (p.length < 5) {
                    continue;
                }
                int sy = Integer.parseInt(p[1]), fw = Integer.parseInt(p[2]), fh = Integer.parseInt(p[3]), n = Integer.parseInt(p[4]);
                if (y + fh > Atlas.H || fw * n > Atlas.W) {
                    continue;
                }
                File f = fetchFile(dir, "pmd/" + p[0] + ".png");
                Bitmap b = f == null ? null : BitmapFactory.decodeFile(f.getAbsolutePath());
                if (b == null || sy + fh > b.getHeight() || fw * n > b.getWidth()) {
                    continue;
                }
                canvas.drawBitmap(Bitmap.createBitmap(b, 0, sy, fw * n, fh), 0, y, null);
                kinds.get(4).add(new float[] {0, y, fw, fh, n});
                y += fh + 2;
            }
        } catch (Exception e) {
            // whatever was built so far is still used
        }
        Atlas a = new Atlas();
        List<float[]> all = new ArrayList<>();
        for (int k = 0; k < 5; k++) {
            a.ranges[k * 2] = all.size();
            a.ranges[k * 2 + 1] = kinds.get(k).size();
            all.addAll(kinds.get(k));
        }
        if (all.size() > 48) {
            return null;
        }
        a.rects = new float[all.size() * 4];
        a.frames = new float[all.size()];
        for (int i = 0; i < all.size(); i++) {
            System.arraycopy(all.get(i), 0, a.rects, i * 4, 4);
            a.frames[i] = all.get(i)[4];
        }
        a.pixels = ByteBuffer.allocateDirect(Atlas.W * Atlas.H * 4);
        sheet.copyPixelsToBuffer(a.pixels);
        a.pixels.rewind();
        sheet.recycle();
        return all.isEmpty() ? null : a;
    }

    private static byte[] readFile(File f) throws IOException {
        try (InputStream in = new java.io.FileInputStream(f); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
            byte[] buf = new byte[8192];
            int n;
            while ((n = in.read(buf)) > 0) {
                out.write(buf, 0, n);
            }
            return out.toByteArray();
        }
    }

    /** The file for a picture on the site: from the headset's cache, or downloaded now. Null if the site does not have it. */
    static File fetchFile(File dir, String rel) {
        try {
            File file = new File(dir, rel.replace('/', '_'));
            File none = new File(dir, rel.replace('/', '_') + ".none");
            if (file.exists()) {
                return file;
            }
            if (none.exists()) {
                return null;
            }
            byte[] data = download(BASE + rel);
            if (data == null) {  // the site does not have it: remember that, so it is not asked for again
                none.createNewFile();
                return null;
            }
            try (FileOutputStream out = new FileOutputStream(file)) {
                out.write(data);
            }
            return file;
        } catch (IOException | RuntimeException e) {
            return null;  // not reachable right now: not remembered, so it is tried again next time
        }
    }
    /** Per room, the game's own landmark models to stand around it (name:size in metres), at most three. */
    private static final String[] LANDMARKS_BY_ROOM = {
        "forest|safari_rest_house:6,safari_den:6",
        "desert|exp_vault:7,summit_boulder:3",
        "coast|cape_lighthouse:14",
        "glacier|exp_beacon:5,summit_boulder:3",
        "canela|rush_gate:8,rocket_tent:5",
        "volcano|rocket_tent:5,exp_beacon:5",
        "cave|ruins_crystals:5,tower_altar:5",
        "encina|encina_shrine:5,encina_kiln:5",
        "iris|iris_shrine:5,johto_torii:7,iris_lantern:3",
        "furia|furia_hut:5,furia_antenna:9",
        "plateado|plateado_hut:5,plateado_cairn:3",
        "mumu|mumu_barn:9,mumu_silo:8",
        "remolino|remolino_arch2:12,remolino_falls:9",
        "arborada|arborada_hut:6,arborada_bridge:8",
        "arrecipolis|arrecipolis_gym:10,arrecipolis_house:5",
        "ruins|ruins_crystals:5,tower_altar:5",
        "daycare|dc_windmill:9,dc_ballstatue:4,dc_tent:5",
        "lobby|dojo:10,billpc:5",
    };
    // where the landmarks stand: angle from straight ahead (degrees, to the right) and distance in metres
    private static final float[][] SPOTS = {{-62f, 20f}, {72f, 25f}, {160f, 17f}};

    /** The landmarks of a room as one list of triangles: nine numbers per corner, and where each one stands. */
    static final class Models {
        float[] verts;
        int[] ranges;  // for each model: first corner, number of corners
        float[] place; // for each model: x and z (metres, in the room's own frame) and the turn that makes it face the middle
        String names = "";
    }

    static Models buildModels(File dir, String id) {
        String spec = null;
        for (String line : LANDMARKS_BY_ROOM) {
            if (line.startsWith(id + "|")) {
                spec = line.substring(id.length() + 1);
            }
        }
        if (spec == null) {
            return null;
        }
        List<float[]> parts = new ArrayList<>();
        StringBuilder names = new StringBuilder();
        int total = 0;
        for (String entry : spec.split(",")) {
            if (parts.size() >= SPOTS.length) {
                break;
            }
            String[] p = entry.split(":");
            File f = fetchFile(dir, "models/" + p[0] + ".glb");
            float[] v = f == null ? null : Glb.load(f, Float.parseFloat(p[1]), 4500);
            if (v == null || total + v.length / Glb.FLOATS_PER_VERTEX > 36000) {
                continue;
            }
            total += v.length / Glb.FLOATS_PER_VERTEX;
            names.append(p[0]).append(' ');
            parts.add(v);
        }
        if (parts.isEmpty()) {
            return null;
        }
        Models m = new Models();
        m.names = names.toString().trim();
        m.verts = new float[total * Glb.FLOATS_PER_VERTEX];
        m.ranges = new int[parts.size() * 2];
        m.place = new float[parts.size() * 3];
        int at = 0;
        for (int i = 0; i < parts.size(); i++) {
            float[] v = parts.get(i);
            System.arraycopy(v, 0, m.verts, at * Glb.FLOATS_PER_VERTEX, v.length);
            m.ranges[i * 2] = at;
            m.ranges[i * 2 + 1] = v.length / Glb.FLOATS_PER_VERTEX;
            at += v.length / Glb.FLOATS_PER_VERTEX;
            double a = Math.toRadians(SPOTS[i][0]);
            float x = (float) (SPOTS[i][1] * Math.sin(a)), z = (float) (-SPOTS[i][1] * Math.cos(a));
            m.place[i * 3] = x;
            m.place[i * 3 + 1] = z;
            m.place[i * 3 + 2] = (float) Math.atan2(-x, -z);  // turned to face the middle of the room
        }
        return m;
    }
    /** One decoded picture ready to hand to the VR side: width and height are 0 when the zone has no such picture. */
    static final class Pic {
        int w, h;
        ByteBuffer pixels;
    }

    /** Loads one picture, from the cache on the headset or else from the site (and then kept). Never returns null. */
    static Pic load(File cacheDir, String rel) {
        Pic pic = new Pic();
        if (rel == null) {
            return pic;
        }
        try {
            File file = new File(cacheDir, rel.replace('/', '_'));
            File none = new File(cacheDir, rel.replace('/', '_') + ".none");
            if (!file.exists()) {
                if (none.exists()) {
                    return pic;
                }
                byte[] data = download(BASE + rel);
                if (data == null) {  // the site does not have it: remember that, so it is not asked for again
                    none.createNewFile();
                    return pic;
                }
                try (FileOutputStream out = new FileOutputStream(file)) {
                    out.write(data);
                }
            }
            Bitmap bmp = BitmapFactory.decodeFile(file.getAbsolutePath());
            if (bmp == null) {
                file.delete();
                return pic;
            }
            pic.w = bmp.getWidth();
            pic.h = bmp.getHeight();
            pic.pixels = ByteBuffer.allocateDirect(pic.w * pic.h * 4);
            bmp.copyPixelsToBuffer(pic.pixels);
            pic.pixels.rewind();
            bmp.recycle();
        } catch (IOException | RuntimeException e) {
            pic.w = 0;
            pic.h = 0;
            pic.pixels = null;
        }
        return pic;
    }

    /** The picture's bytes, or null if the site says it is not there (or cannot be reached right now: then not remembered). */
    private static byte[] download(String address) throws IOException {
        HttpURLConnection c = (HttpURLConnection) new URL(address).openConnection();
        c.setConnectTimeout(15000);
        c.setReadTimeout(30000);
        try {
            int code = c.getResponseCode();
            if (code == 404 || code == 403 || code == 410) {
                return null;
            }
            if (code != 200) {
                throw new IOException("http " + code);
            }
            try (InputStream in = c.getInputStream(); ByteArrayOutputStream out = new ByteArrayOutputStream()) {
                byte[] buf = new byte[16384];
                int n;
                while ((n = in.read(buf)) > 0) {
                    out.write(buf, 0, n);
                    if (out.size() > 8 * 1024 * 1024) {
                        throw new IOException("too big");
                    }
                }
                return out.toByteArray();
            }
        } finally {
            c.disconnect();
        }
    }
}

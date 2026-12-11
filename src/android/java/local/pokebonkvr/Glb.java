package local.pokebonkvr;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;

import java.io.File;
import java.io.FileInputStream;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.charset.StandardCharsets;
import java.util.HashMap;
import java.util.Map;

import org.json.JSONArray;
import org.json.JSONObject;

/**
 * A small reader for the game's .glb models (static meshes, no animation). It flattens the model into plain triangles with
 * one colour per corner, taken from the model's texture, which is all the room needs to show a recognisable landmark.
 * The result is scaled so its largest side is the given size in metres, with its base on the ground at the origin.
 */
final class Glb {
    /** Per corner: x, y, z, normal x, y, z, red, green, blue. */
    static final int FLOATS_PER_VERTEX = 9;

    private final JSONObject root;
    private final ByteBuffer bin;
    private final Map<Integer, int[]> imagePixels = new HashMap<>();
    private final Map<Integer, int[]> imageSize = new HashMap<>();
    private final Map<Integer, float[]> imageAverage = new HashMap<>();
    private float[] out = new float[9 * 3 * 2000];
    private int outCount;  // floats written

    private Glb(JSONObject root, ByteBuffer bin) {
        this.root = root;
        this.bin = bin;
    }

    /** The model's triangles, or null if it cannot be read or has more than maxTriangles. */
    static float[] load(File file, float size, int maxTriangles) {
        try {
            byte[] data = new byte[(int) file.length()];
            try (FileInputStream in = new FileInputStream(file)) {
                int n = 0;
                while (n < data.length) {
                    int r = in.read(data, n, data.length - n);
                    if (r < 0) {
                        break;
                    }
                    n += r;
                }
            }
            ByteBuffer b = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN);
            if (b.getInt(0) != 0x46546C67) {
                return null;  // not "glTF"
            }
            int jsonLen = b.getInt(12);
            JSONObject root = new JSONObject(new String(data, 20, jsonLen, StandardCharsets.UTF_8));
            int binStart = 20 + jsonLen + 8;
            ByteBuffer bin = ByteBuffer.wrap(data, binStart, data.length - binStart).slice().order(ByteOrder.LITTLE_ENDIAN);
            Glb g = new Glb(root, bin);
            JSONArray scenes = root.getJSONArray("scenes");
            JSONArray top = scenes.getJSONObject(root.optInt("scene", 0)).getJSONArray("nodes");
            float[] identity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
            for (int i = 0; i < top.length(); i++) {
                g.visit(top.getInt(i), identity, 0);
            }
            if (g.outCount == 0 || g.outCount / FLOATS_PER_VERTEX / 3 > maxTriangles) {
                return null;
            }
            return g.normalised(size);
        } catch (Exception | OutOfMemoryError e) {
            return null;
        }
    }

    private float[] normalised(float size) {
        float[] v = out;
        float minX = 1e30f, minY = 1e30f, minZ = 1e30f, maxX = -1e30f, maxY = -1e30f, maxZ = -1e30f;
        for (int i = 0; i < outCount; i += FLOATS_PER_VERTEX) {
            minX = Math.min(minX, v[i]);
            maxX = Math.max(maxX, v[i]);
            minY = Math.min(minY, v[i + 1]);
            maxY = Math.max(maxY, v[i + 1]);
            minZ = Math.min(minZ, v[i + 2]);
            maxZ = Math.max(maxZ, v[i + 2]);
        }
        float biggest = Math.max(maxX - minX, Math.max(maxY - minY, maxZ - minZ));
        float s = biggest > 1e-6f ? size / biggest : 1f;
        float cx = (minX + maxX) / 2, cz = (minZ + maxZ) / 2;
        float[] r = new float[outCount];
        System.arraycopy(v, 0, r, 0, outCount);
        for (int i = 0; i < outCount; i += FLOATS_PER_VERTEX) {
            r[i] = (r[i] - cx) * s;
            r[i + 1] = (r[i + 1] - minY) * s;
            r[i + 2] = (r[i + 2] - cz) * s;
        }
        return r;
    }

    // ---- the node tree ---------------------------------------------------------------------------------------------

    private void visit(int nodeIndex, float[] parent, int depth) throws Exception {
        if (depth > 16) {
            return;
        }
        JSONObject node = root.getJSONArray("nodes").getJSONObject(nodeIndex);
        float[] m = mul(parent, local(node));
        if (node.has("mesh")) {
            JSONArray prims = root.getJSONArray("meshes").getJSONObject(node.getInt("mesh")).getJSONArray("primitives");
            for (int i = 0; i < prims.length(); i++) {
                primitive(prims.getJSONObject(i), m);
            }
        }
        JSONArray kids = node.optJSONArray("children");
        if (kids != null) {
            for (int i = 0; i < kids.length(); i++) {
                visit(kids.getInt(i), m, depth + 1);
            }
        }
    }

    private static float[] local(JSONObject n) throws Exception {
        JSONArray mat = n.optJSONArray("matrix");
        if (mat != null && mat.length() == 16) {
            float[] m = new float[16];
            for (int i = 0; i < 16; i++) {
                m[i] = (float) mat.getDouble(i);
            }
            return m;
        }
        float tx = 0, ty = 0, tz = 0, sx = 1, sy = 1, sz = 1, qx = 0, qy = 0, qz = 0, qw = 1;
        JSONArray t = n.optJSONArray("translation"), r = n.optJSONArray("rotation"), s = n.optJSONArray("scale");
        if (t != null) {
            tx = (float) t.getDouble(0);
            ty = (float) t.getDouble(1);
            tz = (float) t.getDouble(2);
        }
        if (r != null) {
            qx = (float) r.getDouble(0);
            qy = (float) r.getDouble(1);
            qz = (float) r.getDouble(2);
            qw = (float) r.getDouble(3);
        }
        if (s != null) {
            sx = (float) s.getDouble(0);
            sy = (float) s.getDouble(1);
            sz = (float) s.getDouble(2);
        }
        // column-major T * R * S
        float xx = qx * qx, yy = qy * qy, zz = qz * qz, xy = qx * qy, xz = qx * qz, yz = qy * qz, wx = qw * qx, wy = qw * qy, wz = qw * qz;
        return new float[] {
            (1 - 2 * (yy + zz)) * sx, 2 * (xy + wz) * sx, 2 * (xz - wy) * sx, 0,
            2 * (xy - wz) * sy, (1 - 2 * (xx + zz)) * sy, 2 * (yz + wx) * sy, 0,
            2 * (xz + wy) * sz, 2 * (yz - wx) * sz, (1 - 2 * (xx + yy)) * sz, 0,
            tx, ty, tz, 1};
    }

    private static float[] mul(float[] a, float[] b) {
        float[] r = new float[16];
        for (int c = 0; c < 4; c++) {
            for (int rr = 0; rr < 4; rr++) {
                float s = 0;
                for (int k = 0; k < 4; k++) {
                    s += a[k * 4 + rr] * b[c * 4 + k];
                }
                r[c * 4 + rr] = s;
            }
        }
        return r;
    }

    // ---- meshes ----------------------------------------------------------------------------------------------------

    private void primitive(JSONObject p, float[] m) throws Exception {
        if (p.optInt("mode", 4) != 4) {
            return;
        }
        JSONObject attrs = p.getJSONObject("attributes");
        float[] pos = floats(attrs.getInt("POSITION"), 3);
        float[] nrm = attrs.has("NORMAL") ? floats(attrs.getInt("NORMAL"), 3) : null;
        float[] uv = attrs.has("TEXCOORD_0") ? floats(attrs.getInt("TEXCOORD_0"), 2) : null;
        int n = pos.length / 3;
        int[] idx = p.has("indices") ? indices(p.getInt("indices")) : null;
        if (idx == null) {
            idx = new int[n - n % 3];
            for (int i = 0; i < idx.length; i++) {
                idx[i] = i;
            }
        }
        // the material: a colour, and maybe a picture to take colours from
        float[] factor = {1, 1, 1};
        int image = -1;
        if (p.has("material")) {
            JSONObject mat = root.getJSONArray("materials").getJSONObject(p.getInt("material"));
            JSONObject pbr = mat.optJSONObject("pbrMetallicRoughness");
            if (pbr != null) {
                JSONArray f = pbr.optJSONArray("baseColorFactor");
                if (f != null) {
                    factor = new float[] {(float) f.getDouble(0), (float) f.getDouble(1), (float) f.getDouble(2)};
                }
                JSONObject bt = pbr.optJSONObject("baseColorTexture");
                if (bt != null) {
                    JSONObject tex = root.getJSONArray("textures").getJSONObject(bt.getInt("index"));
                    image = tex.optInt("source", -1);
                }
            }
        }
        int[] px = null;
        int iw = 0, ih = 0;
        float[] avg = {1, 1, 1};
        if (image >= 0 && uv != null) {
            loadImage(image);
            px = imagePixels.get(image);
            if (px != null) {
                iw = imageSize.get(image)[0];
                ih = imageSize.get(image)[1];
                avg = imageAverage.get(image);
            }
        }
        // one colour per vertex: half what the picture has there, half the picture's average (so large flat faces stay sane)
        float[] col = new float[n * 3];
        for (int i = 0; i < n; i++) {
            float r = 1, g = 1, b = 1;
            if (px != null) {
                float u = uv[i * 2] - (float) Math.floor(uv[i * 2]), v = uv[i * 2 + 1] - (float) Math.floor(uv[i * 2 + 1]);
                int c = px[Math.min(ih - 1, (int) (v * ih)) * iw + Math.min(iw - 1, (int) (u * iw))];
                r = 0.5f * ((c >> 16 & 255) / 255f) + 0.5f * avg[0];
                g = 0.5f * ((c >> 8 & 255) / 255f) + 0.5f * avg[1];
                b = 0.5f * ((c & 255) / 255f) + 0.5f * avg[2];
            }
            col[i * 3] = r * factor[0];
            col[i * 3 + 1] = g * factor[1];
            col[i * 3 + 2] = b * factor[2];
        }
        for (int t = 0; t + 2 < idx.length; t += 3) {
            ensure(FLOATS_PER_VERTEX * 3);
            for (int k = 0; k < 3; k++) {
                int i = idx[t + k];
                float x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
                float nx = nrm == null ? 0 : nrm[i * 3], ny = nrm == null ? 1 : nrm[i * 3 + 1], nz = nrm == null ? 0 : nrm[i * 3 + 2];
                float wx = m[0] * x + m[4] * y + m[8] * z + m[12];
                float wy = m[1] * x + m[5] * y + m[9] * z + m[13];
                float wz = m[2] * x + m[6] * y + m[10] * z + m[14];
                float mx = m[0] * nx + m[4] * ny + m[8] * nz, my = m[1] * nx + m[5] * ny + m[9] * nz, mz = m[2] * nx + m[6] * ny + m[10] * nz;
                float len = (float) Math.sqrt(mx * mx + my * my + mz * mz);
                if (len > 1e-6f) {
                    mx /= len;
                    my /= len;
                    mz /= len;
                }
                out[outCount++] = wx;
                out[outCount++] = wy;
                out[outCount++] = wz;
                out[outCount++] = mx;
                out[outCount++] = my;
                out[outCount++] = mz;
                out[outCount++] = col[i * 3];
                out[outCount++] = col[i * 3 + 1];
                out[outCount++] = col[i * 3 + 2];
            }
        }
    }

    private void ensure(int more) {
        if (outCount + more > out.length) {
            float[] bigger = new float[Math.max(out.length * 2, outCount + more)];
            System.arraycopy(out, 0, bigger, 0, outCount);
            out = bigger;
        }
    }

    private void loadImage(int image) throws Exception {
        if (imagePixels.containsKey(image)) {
            return;
        }
        imagePixels.put(image, null);
        JSONObject im = root.getJSONArray("images").getJSONObject(image);
        if (!im.has("bufferView")) {
            return;
        }
        JSONObject view = root.getJSONArray("bufferViews").getJSONObject(im.getInt("bufferView"));
        int off = view.optInt("byteOffset", 0), len = view.getInt("byteLength");
        byte[] bytes = new byte[len];
        for (int i = 0; i < len; i++) {
            bytes[i] = bin.get(off + i);
        }
        Bitmap bmp = BitmapFactory.decodeByteArray(bytes, 0, len);
        if (bmp == null) {
            return;
        }
        int w = bmp.getWidth(), h = bmp.getHeight();
        int[] px = new int[w * h];
        bmp.getPixels(px, 0, w, 0, 0, w, h);
        bmp.recycle();
        double r = 0, g = 0, b = 0;
        int step = Math.max(1, px.length / 4096), count = 0;
        for (int i = 0; i < px.length; i += step) {
            r += px[i] >> 16 & 255;
            g += px[i] >> 8 & 255;
            b += px[i] & 255;
            count++;
        }
        imagePixels.put(image, px);
        imageSize.put(image, new int[] {w, h});
        imageAverage.put(image, new float[] {(float) (r / count / 255), (float) (g / count / 255), (float) (b / count / 255)});
    }

    // ---- reading accessors -----------------------------------------------------------------------------------------

    private float[] floats(int accessor, int comps) throws Exception {
        JSONObject a = root.getJSONArray("accessors").getJSONObject(accessor);
        int count = a.getInt("count"), type = a.getInt("componentType");
        boolean norm = a.optBoolean("normalized");
        JSONObject view = root.getJSONArray("bufferViews").getJSONObject(a.getInt("bufferView"));
        int base = view.optInt("byteOffset", 0) + a.optInt("byteOffset", 0);
        int size = type == 5126 ? 4 : (type == 5123 || type == 5122) ? 2 : 1;
        int stride = view.optInt("byteStride", 0);
        if (stride == 0) {
            stride = size * comps;
        }
        float[] r = new float[count * comps];
        for (int i = 0; i < count; i++) {
            for (int c = 0; c < comps; c++) {
                int at = base + i * stride + c * size;
                float v;
                switch (type) {
                    case 5126: v = bin.getFloat(at); break;
                    case 5123: v = (bin.getShort(at) & 0xFFFF) / (norm ? 65535f : 1f); break;
                    case 5122: v = bin.getShort(at) / (norm ? 32767f : 1f); break;
                    case 5121: v = (bin.get(at) & 0xFF) / (norm ? 255f : 1f); break;
                    default: v = bin.get(at) / (norm ? 127f : 1f); break;
                }
                r[i * comps + c] = v;
            }
        }
        return r;
    }

    private int[] indices(int accessor) throws Exception {
        JSONObject a = root.getJSONArray("accessors").getJSONObject(accessor);
        int count = a.getInt("count"), type = a.getInt("componentType");
        JSONObject view = root.getJSONArray("bufferViews").getJSONObject(a.getInt("bufferView"));
        int base = view.optInt("byteOffset", 0) + a.optInt("byteOffset", 0);
        int[] r = new int[count];
        for (int i = 0; i < count; i++) {
            r[i] = type == 5125 ? bin.getInt(base + i * 4) : type == 5123 ? bin.getShort(base + i * 2) & 0xFFFF : bin.get(base + i) & 0xFF;
        }
        return r;
    }
}

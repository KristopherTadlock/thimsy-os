package org.json;

import java.util.Iterator;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * What ThimsyHotkeyController and its check use of Android's org.json, for a machine without an AOSP
 * tree (whose own classes the test takes when it is there). The opt methods answer as Android's do:
 * a missing or unfit value gives the fallback, a number read as a string its text.
 */
public class JSONObject {
    private final Map<String, Object> mValues = new LinkedHashMap<>();

    public JSONObject() {
    }

    public JSONObject(String json) throws JSONException {
        Parser p = new Parser(json);
        Object v = p.value();
        p.end();
        if (!(v instanceof JSONObject)) throw new JSONException("not an object: " + json);
        mValues.putAll(((JSONObject) v).mValues);
    }

    public JSONObject put(String key, Object value) throws JSONException {
        if (key == null) throw new JSONException("no name");
        if (value == null) mValues.remove(key);
        else mValues.put(key, value);
        return this;
    }

    public boolean has(String key) {
        return mValues.containsKey(key);
    }

    public Iterator<String> keys() {
        return mValues.keySet().iterator();
    }

    public Object opt(String key) {
        return mValues.get(key);
    }

    public String optString(String key) {
        return optString(key, "");
    }

    public String optString(String key, String fallback) {
        Object v = opt(key);
        return v != null ? String.valueOf(v) : fallback;
    }

    public boolean optBoolean(String key) {
        return optBoolean(key, false);
    }

    public boolean optBoolean(String key, boolean fallback) {
        Object v = opt(key);
        return v instanceof Boolean ? (Boolean) v : fallback;
    }

    public int optInt(String key, int fallback) {
        Object v = opt(key);
        return v instanceof Number ? ((Number) v).intValue() : fallback;
    }

    public long optLong(String key, long fallback) {
        Object v = opt(key);
        return v instanceof Number ? ((Number) v).longValue() : fallback;
    }

    public JSONObject optJSONObject(String key) {
        Object v = opt(key);
        return v instanceof JSONObject ? (JSONObject) v : null;
    }

    public JSONArray optJSONArray(String key) {
        Object v = opt(key);
        return v instanceof JSONArray ? (JSONArray) v : null;
    }

    public long getLong(String key) throws JSONException {
        Object v = opt(key);
        if (!(v instanceof Number)) throw new JSONException("no number: " + key);
        return ((Number) v).longValue();
    }

    public JSONObject getJSONObject(String key) throws JSONException {
        JSONObject v = optJSONObject(key);
        if (v == null) throw new JSONException("no object: " + key);
        return v;
    }

    public JSONArray getJSONArray(String key) throws JSONException {
        JSONArray v = optJSONArray(key);
        if (v == null) throw new JSONException("no array: " + key);
        return v;
    }

    @Override
    public String toString() {
        StringBuilder b = new StringBuilder("{");
        for (Map.Entry<String, Object> e : mValues.entrySet()) {
            if (b.length() > 1) b.append(',');
            b.append(quote(e.getKey())).append(':').append(text(e.getValue()));
        }
        return b.append('}').toString();
    }

    static String text(Object v) {
        return v instanceof String ? quote((String) v) : String.valueOf(v);
    }

    private static String quote(String s) {
        StringBuilder b = new StringBuilder("\"");
        for (char c : s.toCharArray()) {
            if (c == '"' || c == '\\') b.append('\\').append(c);
            else if (c < 0x20) b.append(String.format("\\%c%04x", 'u', (int) c));
            else b.append(c);
        }
        return b.append('"').toString();
    }

    /** One JSON text. */
    private static final class Parser {
        private final String mText;
        private int mAt;

        Parser(String text) {
            mText = text;
        }

        private JSONException bad(String what) {
            return new JSONException(what + " at " + mAt);
        }

        private char next() throws JSONException {   // the next character after any space, not taken
            while (mAt < mText.length() && Character.isWhitespace(mText.charAt(mAt))) mAt++;
            if (mAt >= mText.length()) throw bad("end of the text");
            return mText.charAt(mAt);
        }

        private boolean take(char c) throws JSONException {
            if (next() != c) return false;
            mAt++;
            return true;
        }

        void end() throws JSONException {
            if (!mText.substring(mAt).trim().isEmpty()) throw bad("text after the value");
        }

        Object value() throws JSONException {
            char c = next();
            if (c == '{') return object();
            if (c == '[') return array();
            if (c == '"') return string();
            int from = mAt;
            while (mAt < mText.length() && ",]} \t\r\n".indexOf(mText.charAt(mAt)) < 0) mAt++;
            String word = mText.substring(from, mAt);
            if (word.equals("true")) return Boolean.TRUE;
            if (word.equals("false")) return Boolean.FALSE;
            if (word.equals("null")) return "null";
            try {
                if (word.matches("-?[0-9]+")) {
                    long n = Long.parseLong(word);
                    if (n == (int) n) return (int) n;
                    return n;
                }
                return Double.valueOf(word);
            } catch (NumberFormatException e) {
                throw bad("no value: " + word);
            }
        }

        private JSONObject object() throws JSONException {
            JSONObject o = new JSONObject();
            mAt++;
            if (take('}')) return o;
            do {
                if (next() != '"') throw bad("no name");
                String key = string();
                if (!take(':')) throw bad("no colon");
                o.put(key, value());
            } while (take(','));
            if (!take('}')) throw bad("no end of the object");
            return o;
        }

        private JSONArray array() throws JSONException {
            JSONArray a = new JSONArray();
            mAt++;
            if (take(']')) return a;
            do {
                a.put(value());
            } while (take(','));
            if (!take(']')) throw bad("no end of the array");
            return a;
        }

        private String string() throws JSONException {
            StringBuilder b = new StringBuilder();
            for (mAt++; mAt < mText.length(); mAt++) {
                char c = mText.charAt(mAt);
                if (c == '"') {
                    mAt++;
                    return b.toString();
                }
                if (c == '\\' && ++mAt < mText.length()) {
                    c = mText.charAt(mAt);
                    int plain = "nrtbf".indexOf(c);
                    if (plain >= 0) {
                        c = "\n\r\t\b\f".charAt(plain);
                    } else if (c == 'u') {
                        if (mAt + 4 >= mText.length()) throw bad("cut-off escape");
                        c = (char) Integer.parseInt(mText.substring(mAt + 1, mAt + 5), 16);
                        mAt += 4;
                    }
                }
                b.append(c);
            }
            throw bad("no end of the string");
        }
    }
}

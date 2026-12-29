package org.json;

import java.util.ArrayList;
import java.util.List;

/** See JSONObject. */
public class JSONArray {
    private final List<Object> mValues = new ArrayList<>();

    public JSONArray put(Object value) {
        mValues.add(value);
        return this;
    }

    public int length() {
        return mValues.size();
    }

    public Object opt(int i) {
        return i >= 0 && i < mValues.size() ? mValues.get(i) : null;
    }

    public String optString(int i) {
        Object v = opt(i);
        return v != null ? String.valueOf(v) : "";
    }

    public JSONObject getJSONObject(int i) throws JSONException {
        Object v = opt(i);
        if (!(v instanceof JSONObject)) throw new JSONException("no object at " + i);
        return (JSONObject) v;
    }

    @Override
    public String toString() {
        StringBuilder b = new StringBuilder("[");
        for (Object v : mValues) {
            if (b.length() > 1) b.append(',');
            b.append(JSONObject.text(v));
        }
        return b.append(']').toString();
    }
}

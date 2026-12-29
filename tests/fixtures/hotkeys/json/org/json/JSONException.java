package org.json;

/** For the tests, where no AOSP tree has the real one. Checked, as on Android. */
public class JSONException extends Exception {
    public JSONException(String s) {
        super(s);
    }
}

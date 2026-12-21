package android.view;

/** The parts ThimsyHotkeyController uses, with Android's values. Tests may
 *  register slot devices through InputManager's stand-in. */
public final class InputDevice {
    public static final int SOURCE_KEYBOARD = 0x00000101;
    public static final int SOURCE_GAMEPAD = 0x00000401;

    private final int mId;
    private final String mName;
    private final String mDescriptor;
    private final int mVendorId;
    private final int mProductId;

    public InputDevice(int id, String name, String descriptor, int vendorId, int productId) {
        mId = id;
        mName = name;
        mDescriptor = descriptor;
        mVendorId = vendorId;
        mProductId = productId;
    }

    public int getId() { return mId; }
    public String getName() { return mName; }
    public String getDescriptor() { return mDescriptor; }
    public int getVendorId() { return mVendorId; }
    public int getProductId() { return mProductId; }
}

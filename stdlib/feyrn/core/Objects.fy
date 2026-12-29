namespace feyrn.core;

/// Static utility helpers analogous to `java.util.Objects`.
*no-gc
public class Objects {
    /// Returns the SipHash-based hash code of `obj`, or `0L` if `obj` is `null`.
    public class-manage hashCode (long) {
        -arg obj: any?;
        if obj == null => return 0L;
        return obj.hashCode;
    }

    /// Combines the hash codes of multiple values into a single hash code.
    public class-manage hash (long) {
        -arg values: any?[];
        h: long = 17L;
        for i in 0 ..< values.len {
            v = values[i];
            vh: long = 0L;
            if v != null => vh = v.hashCode;
            h = h * 31L + vh;
        }
        return h;
    }

    /// Null-safe equality check between two values.
    public class-manage equals (bool) {
        -arg a: any?;
        -arg b: any?;
        if a == null && b == null => return true;
        if a == null || b == null => return false;
        return a.equals <- b;
    }

    /// Returns `obj` if non-null, otherwise throws `NullPointerException`.
    public class-manage requireNonNull<T> (T) {
        -arg obj: T?;
        -arg message: string = "Object must not be null";
        if obj == null {
            (new NullPointerException <- message).throw;
        }
        return obj as T;
    }
}

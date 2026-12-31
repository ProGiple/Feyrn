namespace feyrn.core;

/// Pure-Feyrn string manipulation utilities available automatically across all modules (`feyrn.core`).
*no-gc
public class StringUtil {
    // === Null / Blank Checks & Defaults ===

    /// Checks whether a nullable string is `null` or has length 0.
    /// *param s: string? — nullable input string
    /// *returns bool — true if `s == null` or `s.len == 0`
    /// *show StringUtil.isNullOrEmpty <- name
    public class-manage lock isNullOrEmpty (bool) {
        -arg s: string?;

        if s == null => return true;

        val: string = s;
        return val.len == 0;
    }

    /// Checks whether a nullable string is `null`, empty, or whitespace-only.
    /// *param s: string? — nullable input string
    /// *returns bool — true if `s == null` or blank
    /// *show StringUtil.isNullOrBlank <- line
    public class-manage lock isNullOrBlank (bool) {
        -arg s: string?;

        if s == null => return true;

        val: string = s;
        return val.isBlank;
    }

    /// Returns `fallback` if `s` is `null` or empty; otherwise returns `s`.
    /// *param s: string? — nullable input string
    /// *param fallback: string — default value (defaults to `""`)
    /// *returns string — non-empty string
    public class-manage lock defaultIfEmpty (string) {
        -arg s: string?;
        -arg fallback: string = "";

        if s == null => return fallback;

        val: string = s;
        if val.len == 0 => return fallback;
        return val;
    }

    /// Returns `fallback` if `s` is `null` or blank; otherwise returns `s`.
    /// *param s: string? — nullable input string
    /// *param fallback: string — default value (defaults to `""`)
    /// *returns string — non-blank string
    public class-manage lock defaultIfBlank (string) {
        -arg s: string?;
        -arg fallback: string = "";

        if s == null => return fallback;

        val: string = s;
        if val.isBlank => return fallback;
        return val;
    }

    // === Transformation & Padding ===

    class-manage lock joinParts (string) {
        link -arg parts: string[];
        -arg initCount: int;

        count: int = initCount;
        if count <= 0 => return "";
        while count > 1 do {
            outIdx: int = 0;
            i: int = 0;
            while i + 1 < count do {
                parts[outIdx] = parts[i] + parts[i + 1];
                outIdx += 1;
                i += 2;
            }
            if i < count {
                parts[outIdx] = parts[i];
                outIdx += 1;
            }
            count = outIdx;
        }
        return parts[0];
    }

    /// Reverses the character order of `s`.
    /// *param s: string — input string
    /// *returns string — reversed string copy
    /// *show StringUtil.reverse <- "abc"  // "cba"
    public class-manage lock reverse (string) {
        -arg s: string;

        n: int = s.len;
        if n <= 1 => return s;

        scoped parts = new string[n];
        count: int = 0;
        i: int = 0;
        while i < n do {
            b: int = (s.charCodeAt <- i) & 255;
            seqLen: int = 1;
            if b >= 240 && i + 4 <= n => seqLen = 4;
            else-if b >= 224 && i + 3 <= n => seqLen = 3;
            else-if b >= 192 && i + 2 <= n => seqLen = 2;
            parts[count] = s.substring <- i, i + seqLen;
            count += 1;
            i += seqLen;
        }
        scoped rev = new string[count];
        for j in 0 ..< count => rev[j] = parts[count - 1 - j];
        return joinParts <- rev, count;
    }

    /// Left-pads `s` with `padChar` until its length reaches at least `width`.
    /// *param s: string — input string
    /// *param width: int — desired minimum length
    /// *param padChar: string — padding character (defaults to `" "`)
    /// *returns string — padded string
    /// *show StringUtil.padLeft <- "7", 3, "0"  // "007"
    public class-manage lock padLeft (string) {
        -arg s: string;
        -arg width: int;
        -arg padChar: string = " ";

        if s.len >= width || padChar.len == 0 => return s;

        padUnit: string = padChar.charAt <- 0;
        need: int = width - s.len;
        return padUnit.repeat <- need .. + s;
    }

    /// Right-pads `s` with `padChar` until its length reaches at least `width`.
    /// *param s: string — input string
    /// *param width: int — desired minimum length
    /// *param padChar: string — padding character (defaults to `" "`)
    /// *returns string — padded string
    public class-manage lock padRight (string) {
        -arg s: string;
        -arg width: int;
        -arg padChar: string = " ";

        if s.len >= width || padChar.len == 0 => return s;

        padUnit: string = padChar.charAt <- 0;
        need: int = width - s.len;
        return s + (padUnit.repeat <- need);
    }

    /// Centers `s` within a field of length `width`, padding both sides with `padChar`.
    /// *param s: string — input string
    /// *param width: int — target width
    /// *param padChar: string — padding character (defaults to `" "`)
    /// *returns string — centered string
    public class-manage lock center (string) {
        -arg s: string;
        -arg width: int;
        -arg padChar: string = " ";

        if s.len >= width || padChar.len == 0 => return s;

        padUnit: string = padChar.charAt <- 0;
        total: int = width - s.len;
        left: int = total / 2;
        right: int = total - left;
        return padUnit.repeat <- left .. + s + (padUnit.repeat <- right);
    }

    public class-manage lock truncate (string) {
        -arg s: string;
        -arg maxLen: int;
        -arg ellipsis: string = "...";

        if maxLen <= 0 => return "";
        if s.len <= maxLen => return s;
        if maxLen <= ellipsis.len => return ellipsis.substring <- 0, maxLen;

        return s.substring <- 0, maxLen - ellipsis.len .. + ellipsis;
    }

    // === Case Conversion ===

    public class-manage lock capitalize (string) {
        -arg s: string;

        if s.len == 0 => return s;

        head: string = (s.substring <- 0, 1).toUpperCase;
        if s.len == 1 => return head;

        return head + (s.substring <- 1);
    }

    public class-manage lock uncapitalize (string) {
        -arg s: string;

        if s.len == 0 => return s;

        head: string = (s.substring <- 0, 1).toLowerCase;
        if s.len == 1 => return head;

        return head + (s.substring <- 1);
    }

    public class-manage lock camelToSnake (string) {
        -arg s: string;

        n: int = s.len;
        if n == 0 => return s;

        scoped parts = new string[n * 2];
        count: int = 0;

        for i in 0 ..< n {
            c: int = s.charCodeAt <- i;
            ch: string = s.charAt <- i;

            if c >= 65 && c <= 90 {
                if i > 0 {
                    parts[count] = "_";
                    count += 1;
                }
                parts[count] = ch.toLowerCase;
                count += 1;
            } else {
                parts[count] = ch;
                count += 1;
            }
        }

        return joinParts <- parts, count;
    }

    public class-manage lock snakeToCamel (string) {
        -arg s: string;

        n: int = s.len;
        if n == 0 => return s;

        scoped parts = new string[n];
        count: int = 0;
        upperNext: bool = false;

        for i in 0 ..< n {
            ch: string = s.charAt <- i;

            if ch == "_" {
                if count > 0 => upperNext = true;
            } else-if upperNext {
                parts[count] = ch.toUpperCase;
                count += 1;
                upperNext = false;
            } else {
                parts[count] = ch.toLowerCase;
                count += 1;
            }
        }

        return joinParts <- parts, count;
    }

    // === Search, Slicing & Joining ===

    public class-manage lock countOccurrences (int) {
        -arg text: string;
        -arg needle: string;

        if needle.len == 0 || text.len < needle.len => return 0;

        count: int = 0;
        pos: int = 0;

        while pos <= text.len - needle.len do {
            rest: string = text.substring <- pos;
            idx: int = rest.indexOf <- needle;
            if idx < 0 => break;

            count = count + 1;
            pos = pos + idx + needle.len;
        }

        return count;
    }

    public class-manage lock removePrefix (string) {
        -arg s: string;
        -arg prefix: string;

        if prefix.len > 0 && (s.startsWith <- prefix) => return s.substring <- prefix.len;
        return s;
    }

    public class-manage lock removeSuffix (string) {
        -arg s: string;
        -arg suffix: string;

        if suffix.len > 0 && (s.endsWith <- suffix) => return s.substring <- 0, s.len - suffix.len;
        return s;
    }

    public class-manage lock join (string) {
        -arg parts: string[];
        -arg sep: string = ",";

        if parts.len == 0 => return "";
        if parts.len == 1 => return parts[0];

        total: int = parts.len * 2 - 1;
        scoped flat = new string[total];
        idx: int = 0;

        for i in 0 ..< parts.len {
            if i > 0 {
                flat[idx] = sep;
                idx += 1;
            }
            flat[idx] = parts[i];
            idx += 1;
        }

        return joinParts <- flat, idx;
    }

    public class-manage lock substringBetween (string) {
        -arg s: string;
        -arg open: string;
        -arg close: string;

        start: int = s.indexOf <- open;
        if start < 0 => return "";

        afterOpen: int = start + open.len;
        tail: string = s.substring <- afterOpen;
        end: int = tail.indexOf <- close;
        if end < 0 => return "";

        return tail.substring <- 0, end;
    }

    // === Character Classification ===

    public class-manage lock isDigits (bool) {
        -arg s: string;

        if s.len == 0 => return false;

        for i in 0 ..< s.len {
            c: int = s.charCodeAt <- i;
            if c < 48 || c > 57 => return false;
        }

        return true;
    }

    public class-manage lock isAlpha (bool) {
        -arg s: string;

        if s.len == 0 => return false;

        for i in 0 ..< s.len {
            c: int = s.charCodeAt <- i;
            isUpper: bool = c >= 65 && c <= 90;
            isLower: bool = c >= 97 && c <= 122;
            if !isUpper && !isLower => return false;
        }

        return true;
    }

    public class-manage lock isAlphaNumeric (bool) {
        -arg s: string;

        if s.len == 0 => return false;

        for i in 0 ..< s.len {
            c: int = s.charCodeAt <- i;
            isUpper: bool = c >= 65 && c <= 90;
            isLower: bool = c >= 97 && c <= 122;
            isDig: bool = c >= 48 && c <= 57;
            if !isUpper && !isLower && !isDig => return false;
        }

        return true;
    }

    // === Numeric Parsing ===

    public class-manage lock parseLong (long) {
        -arg s: string;

        t: string = s.trim;
        if t.len == 0 => return 0L;

        neg: bool = false;
        idx: int = 0;

        if t.charCodeAt <- 0 .. == 45 {
            neg = true;
            idx = 1;
        } else-if t.charCodeAt <- 0 .. == 43 => idx = 1;

        acc: long = 0L;

        while idx < t.len do {
            c: int = t.charCodeAt <- idx;
            if c < 48 || c > 57 => break;

            acc = acc * 10L + ((c - 48) as long);
            idx = idx + 1;
        }

        if neg => return -acc;
        return acc;
    }

    public class-manage lock parseInt (int) {
        -arg s: string;

        return parseLong <- s .. as int;
    }

    public class-manage lock parseDouble (double) {
        -arg s: string;

        t: string = s.trim;
        if t.len == 0 => return 0.0;

        neg: bool = false;
        idx: int = 0;
        if t.charCodeAt <- 0 .. == 45 {
            neg = true;
            idx = 1;
        } else-if t.charCodeAt <- 0 .. == 43 => idx = 1;

        intPart: double = 0.0;
        while idx < t.len do {
            c: int = t.charCodeAt <- idx;
            if c < 48 || c > 57 => break;
            intPart = intPart * 10.0 + ((c - 48) as double);
            idx = idx + 1;
        }

        fracPart: double = 0.0;
        scale: double = 0.1;
        if idx < t.len && (t.charCodeAt <- idx .. == 46) {
            idx = idx + 1;
            while idx < t.len do {
                c: int = t.charCodeAt <- idx;
                if c < 48 || c > 57 => break;
                fracPart = fracPart + ((c - 48) as double) * scale;
                scale = scale * 0.1;
                idx = idx + 1;
            }
        }

        res: double = intPart + fracPart;
        if idx < t.len && ((t.charCodeAt <- idx .. == 101) || (t.charCodeAt <- idx .. == 69)) {
            idx = idx + 1;
            expNeg: bool = false;
            if idx < t.len && (t.charCodeAt <- idx .. == 45) {
                expNeg = true;
                idx = idx + 1;
            } else-if idx < t.len && (t.charCodeAt <- idx .. == 43) {
                idx = idx + 1;
            }
            expVal: int = 0;
            while idx < t.len do {
                c: int = t.charCodeAt <- idx;
                if c < 48 || c > 57 => break;
                expVal = expVal * 10 + (c - 48);
                idx = idx + 1;
            }
            factor: double = 1.0;
            for _ in 0 ..< expVal {
                factor = factor * 10.0;
            }
            if expNeg {
                res = res / factor;
            } else {
                res = res * factor;
            }
        }

        if neg => return -res;
        return res;
    }
}

namespace feyrn.net;

import feyrn.util.HashMap;

/// RFC 3986 URI parser, builder, and percent-encoding helper.
public class Uri {
    public field scheme: string = "";
    public field userInfo: string = "";
    public field host: string = "";
    public field port: int = -1;
    public field path: string = "";
    public field query: string = "";
    public field fragment: string = "";

    private class-manage byteToStr (string) {
        -arg code: int;
        c = code & 0xFF;
        if c == 9 => return "\t";
        if c == 10 => return "\n";
        if c == 13 => return "\r";
        if c >= 32 && c <= 126 {
            table = " !\"#$%&'()*+,-./0123456789:;<=>?@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`abcdefghijklmnopqrstuvwxyz{|}~";
            return table.charAt <- (c - 32);
        }
        return "?";
    }

    private class-manage hexValue (int) {
        -arg ch: string;
        if ch.len == 0 => return -1;
        c = ch.charCodeAt <- 0;
        if c >= 48 && c <= 57 => return c - 48;
        if c >= 65 && c <= 70 => return c - 55;
        if c >= 97 && c <= 102 => return c - 87;
        return -1;
    }

    private class-manage isUnreserved (bool) {
        -arg c: int;
        if c >= 65 && c <= 90 => return true;
        if c >= 97 && c <= 122 => return true;
        if c >= 48 && c <= 57 => return true;
        return c == 45 || c == 95 || c == 46 || c == 126;
    }

    public class-manage encode (string) {
        -arg s: string;
        hexChars = "0123456789ABCDEF";
        out = "";
        for i in 0 ..< s.len {
            c = s.charCodeAt <- i;
            if isUnreserved <- c {
                out = out + (s.charAt <- i);
            } else {
                hi = (c >> 4) & 0x0F;
                lo = c & 0x0F;
                out = out + "%" + (hexChars.charAt <- hi) + (hexChars.charAt <- lo);
            }
        }
        return out;
    }

    public class-manage decode (string) {
        -arg s: string;
        out = "";
        i = 0;
        while i < s.len do {
            ch = s.charAt <- i;
            if ch == "+" {
                out = out + " ";
                i = i + 1;
            } else-if ch == "%" && i + 2 < s.len {
                hi = hexValue <- (s.charAt <- i + 1);
                lo = hexValue <- (s.charAt <- i + 2);
                if hi >= 0 && lo >= 0 {
                    out = out + (Uri.byteToStr <- ((hi << 4) | lo));
                    i = i + 3;
                } else {
                    out = out + ch;
                    i = i + 1;
                }
            } else {
                out = out + ch;
                i = i + 1;
            }
        }
        return out;
    }

    public class-manage parse (Uri) {
        -arg raw: string;
        u = new Uri;
        rest = raw.trim;

        hashIdx = rest.indexOf <- "#";
        if hashIdx >= 0 {
            u.fragment = rest.substring <- hashIdx + 1, rest.len;
            rest = rest.substring <- 0, hashIdx;
        }

        qIdx = rest.indexOf <- "?";
        if qIdx >= 0 {
            u.query = rest.substring <- qIdx + 1, rest.len;
            rest = rest.substring <- 0, qIdx;
        }

        schemeIdx = rest.indexOf <- "://";
        if schemeIdx >= 0 {
            u.scheme = (rest.substring <- 0, schemeIdx).toLowerCase;
            rest = rest.substring <- schemeIdx + 3, rest.len;

            slashIdx = rest.indexOf <- "/";
            authority = rest;
            if slashIdx >= 0 {
                authority = rest.substring <- 0, slashIdx;
                u.path = rest.substring <- slashIdx, rest.len;
            } else {
                u.path = "/";
            }

            atIdx = authority.indexOf <- "@";
            if atIdx >= 0 {
                u.userInfo = authority.substring <- 0, atIdx;
                authority = authority.substring <- atIdx + 1, authority.len;
            }

            if authority.startsWith <- "[" {
                closeIdx = authority.indexOf <- "]";
                if closeIdx >= 0 {
                    u.host = authority.substring <- 1, closeIdx;
                    if closeIdx + 1 < authority.len && (authority.charAt <- closeIdx + 1) == ":" {
                        pStr = authority.substring <- closeIdx + 2, authority.len;
                        u.port = StringUtil.parseInt <- pStr;
                    }
                } else {
                    u.host = authority;
                }
            } else {
                colonIdx = authority.indexOf <- ":";
                if colonIdx >= 0 {
                    u.host = authority.substring <- 0, colonIdx;
                    pStr = authority.substring <- colonIdx + 1, authority.len;
                    if pStr.len > 0 => u.port = StringUtil.parseInt <- pStr;
                } else {
                    u.host = authority;
                }
            }
        } else {
            u.path = rest;
        }
        return u;
    }

    public queryParams (HashMap<string, string>) {
        params = new HashMap<string, string>;
        if this.query.len == 0 => return params;
        parts = this.query.split <- "&";
        for i in 0 ..< parts.len {
            part = parts[i];
            if part.len == 0 => proceed;
            eqIdx = part.indexOf <- "=";
            if eqIdx >= 0 {
                k = Uri.decode <- (part.substring <- 0, eqIdx);
                v = Uri.decode <- (part.substring <- eqIdx + 1, part.len);
                params.put <- k, v;
            } else {
                k = Uri.decode <- part;
                params.put <- k, "";
            }
        }
        return params;
    }

    public queryParam (string?) {
        -arg name: string;
        if this.query.len == 0 => return null;
        parts = this.query.split <- "&";
        for i in 0 ..< parts.len {
            part = parts[i];
            if part.len == 0 => proceed;
            eqIdx = part.indexOf <- "=";
            if eqIdx >= 0 {
                k = Uri.decode <- (part.substring <- 0, eqIdx);
                if k == name {
                    return Uri.decode <- (part.substring <- eqIdx + 1, part.len);
                }
            } else {
                k = Uri.decode <- part;
                if k == name => return "";
            }
        }
        return null;
    }

    public toString (string) {
        out = "";
        if this.scheme.len > 0 {
            out = out + "$[this.scheme]://";
            if this.userInfo.len > 0 => out = out + "$[this.userInfo]@";
            out = out + this.host;
            if this.port >= 0 => out = out + ":$[this.port]";
        }
        out = out + this.path;
        if this.query.len > 0 => out = out + "?$[this.query]";
        if this.fragment.len > 0 => out = out + "#$[this.fragment]";
        return out;
    }
}

namespace feyrn.io;

/// Resizable binary buffer with configurable Big-Endian (network) or Little-Endian byte ordering.
public class ByteBuffer {
    private field buf: ubyte[] = [];
    private field pos: int = 0;
    private field lim: int = 0;
    private field bigEndian: bool = true;

    constructor {
        -arg capacity: int = 64;
        if capacity > 0 {
            this.buf = new ubyte[capacity];
        }
        this.pos = 0;
        this.lim = 0;
        this.bigEndian = true;
    }

    public class-manage allocate (ByteBuffer) {
        -arg capacity: int = 64;
        return new ByteBuffer <- capacity;
    }

    public class-manage wrap (ByteBuffer) {
        -arg bytes: ubyte[];
        bb = new ByteBuffer <- 0;
        bb.buf = copy bytes;
        bb.pos = 0;
        bb.lim = bb.buf.len;
        return bb;
    }

    public orderBigEndian (this) {
        this.bigEndian = true;
        return this;
    }

    public orderLittleEndian (this) {
        this.bigEndian = false;
        return this;
    }

    public isBigEndian (bool) => this.bigEndian;
    public position (int) => this.pos;
    public limit (int) => this.lim;
    public capacity (int) => this.buf.len;
    public remaining (int) {
        if this.lim > this.pos => return this.lim - this.pos;
        return 0;
    }

    public flip (this) {
        this.lim = this.pos;
        this.pos = 0;
        return this;
    }

    public clear (this) {
        this.pos = 0;
        this.lim = 0;
        return this;
    }

    public rewind (this) {
        this.pos = 0;
        return this;
    }

    private ensureCapacity {
        -arg extra: int;
        needed = this.pos + extra;
        if needed <= this.buf.len => return;
        newCap = this.buf.len * 2;
        if this.buf.len < 64 => newCap = 64;
        while newCap < needed do { newCap = newCap * 2; }
        grown = new ubyte[newCap];
        for i in 0 ..< this.lim {
            if i < this.buf.len => grown[i] = this.buf[i];
        }
        this.buf = grown;
    }

    public writeByte (this) {
        -arg b: int;
        ensureCapacity <- 1;
        this.buf[this.pos] = (b & 0xFF) as ubyte;
        this.pos = this.pos + 1;
        if this.pos > this.lim => this.lim = this.pos;
        return this;
    }

    public writeShort (this) {
        -arg v: int;
        ensureCapacity <- 2;
        if this.bigEndian {
            this.buf[this.pos] = ((v >> 8) & 0xFF) as ubyte;
            this.buf[this.pos + 1] = (v & 0xFF) as ubyte;
        } else {
            this.buf[this.pos] = (v & 0xFF) as ubyte;
            this.buf[this.pos + 1] = ((v >> 8) & 0xFF) as ubyte;
        }
        this.pos = this.pos + 2;
        if this.pos > this.lim => this.lim = this.pos;
        return this;
    }

    public writeInt (this) {
        -arg v: int;
        ensureCapacity <- 4;
        if this.bigEndian {
            this.buf[this.pos] = ((v >> 24) & 0xFF) as ubyte;
            this.buf[this.pos + 1] = ((v >> 16) & 0xFF) as ubyte;
            this.buf[this.pos + 2] = ((v >> 8) & 0xFF) as ubyte;
            this.buf[this.pos + 3] = (v & 0xFF) as ubyte;
        } else {
            this.buf[this.pos] = (v & 0xFF) as ubyte;
            this.buf[this.pos + 1] = ((v >> 8) & 0xFF) as ubyte;
            this.buf[this.pos + 2] = ((v >> 16) & 0xFF) as ubyte;
            this.buf[this.pos + 3] = ((v >> 24) & 0xFF) as ubyte;
        }
        this.pos = this.pos + 4;
        if this.pos > this.lim => this.lim = this.pos;
        return this;
    }

    public writeLong (this) {
        -arg v: long;
        ensureCapacity <- 8;
        if this.bigEndian {
            for i in 0 ..< 8 {
                shift = (7 - i) * 8;
                this.buf[this.pos + i] = ((v >> (shift as long)) & 0xFFL) as ubyte;
            }
        } else {
            for i in 0 ..< 8 {
                shift = i * 8;
                this.buf[this.pos + i] = ((v >> (shift as long)) & 0xFFL) as ubyte;
            }
        }
        this.pos = this.pos + 8;
        if this.pos > this.lim => this.lim = this.pos;
        return this;
    }

    public writeBytes (this) {
        -arg bytes: ubyte[];
        ensureCapacity <- bytes.len;
        for i in 0 ..< bytes.len {
            this.buf[this.pos + i] = bytes[i];
        }
        this.pos = this.pos + bytes.len;
        if this.pos > this.lim => this.lim = this.pos;
        return this;
    }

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

    public writeUtf8 (this) {
        -arg s: string;
        n = s.len;
        ensureCapacity <- n;
        i = 0;
        while i < n do {
            c = s.charCodeAt <- i;
            this.buf[this.pos] = (c & 0xFF) as ubyte;
            this.pos = this.pos + 1;
            if this.pos > this.lim => this.lim = this.pos;
            i = i + 1;
        }
        return this;
    }

    public readByte (int) {
        if this.pos >= this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readByte"; ex.throw; }
        b = (this.buf[this.pos] as int) & 0xFF;
        this.pos = this.pos + 1;
        return b;
    }

    public readShort (int) {
        if this.pos + 2 > this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readShort"; ex.throw; }
        b0 = (this.buf[this.pos] as int) & 0xFF;
        b1 = (this.buf[this.pos + 1] as int) & 0xFF;
        this.pos = this.pos + 2;
        if this.bigEndian => return (b0 << 8) | b1;
        return (b1 << 8) | b0;
    }

    public readInt (int) {
        if this.pos + 4 > this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readInt"; ex.throw; }
        b0 = (this.buf[this.pos] as int) & 0xFF;
        b1 = (this.buf[this.pos + 1] as int) & 0xFF;
        b2 = (this.buf[this.pos + 2] as int) & 0xFF;
        b3 = (this.buf[this.pos + 3] as int) & 0xFF;
        this.pos = this.pos + 4;
        if this.bigEndian => return (b0 << 24) | (b1 << 16) | (b2 << 8) | b3;
        return (b3 << 24) | (b2 << 16) | (b1 << 8) | b0;
    }

    public readLong (long) {
        if this.pos + 8 > this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readLong"; ex.throw; }
        res: long = 0L;
        if this.bigEndian {
            for i in 0 ..< 8 {
                res = (res << 8L) | ((this.buf[this.pos + i] as long) & 0xFFL);
            }
        } else {
            for i in 0 ..< 8 {
                shift = i * 8;
                res = res | (((this.buf[this.pos + i] as long) & 0xFFL) << (shift as long));
            }
        }
        this.pos = this.pos + 8;
        return res;
    }

    public readBytes (ubyte[]) {
        -arg count: int;
        if count <= 0 => return [];
        if this.pos + count > this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readBytes"; ex.throw; }
        out = new ubyte[count];
        for i in 0 ..< count {
            out[i] = this.buf[this.pos + i];
        }
        this.pos = this.pos + count;
        return out;
    }

    public readUtf8 (string) {
        -arg byteLen: int;
        if byteLen <= 0 => return "";
        if this.pos + byteLen > this.lim { ex = new IndexOutOfBoundsException <- "ByteBuffer underflow in readUtf8"; ex.throw; }
        out = "";
        for i in 0 ..< byteLen {
            b = (this.buf[this.pos + i] as int) & 0xFF;
            out = out + (ByteBuffer.byteToStr <- b);
        }
        this.pos = this.pos + byteLen;
        return out;
    }

    public toBytes (ubyte[]) {
        out = new ubyte[this.lim];
        for i in 0 ..< this.lim {
            out[i] = this.buf[i];
        }
        return out;
    }

    public toHex (string) {
        hexChars = "0123456789abcdef";
        out = "";
        for i in 0 ..< this.lim {
            b = (this.buf[i] as int) & 0xFF;
            hi = (b >> 4) & 0x0F;
            lo = b & 0x0F;
            out = out + (hexChars.charAt <- hi) + (hexChars.charAt <- lo);
        }
        return out;
    }
}

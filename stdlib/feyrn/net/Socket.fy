namespace feyrn.net;

/// Checked exception thrown on TCP socket connection or I/O errors.
*no-gc
public class SocketException {
    parent this public CheckedException;

    constructor {
        -arg msg: string = "SocketException";
        construct CheckedException <- msg;
    }
}

/// Cross-platform non-blocking TCP client socket backed by the Feyrn VM socket PAL (`epoll`/`poll`/`WSAPoll`).
*native
*no-gc
public scoped class TcpSocket {
    contract this public Closeable;
    phase Open, Closed;

    public class-manage connect (TcpSocket~) {
        -arg host: string;
        -arg port: int;
        -arg timeoutMs: int = 5000;
        return new TcpSocket;
    }

    public isOpen (bool) => false;
    public phase Open send (int~) { -arg data: string; return 0; }
    public phase Open sendBytes (int~) { -arg data: ubyte[]; return 0; }
    public phase Open recv (string~) { -arg maxBytes: int = 4096; return ""; }
    public phase Open recvBytes (ubyte[]~) { -arg maxBytes: int = 4096; return []; }
    public phase Open close => phase = Closed;
    destructor {}
}

/// Cross-platform TCP listener socket supporting ephemeral port binding (`port = 0`) and timed accept.
*native
*no-gc
public scoped class TcpServer {
    contract this public Closeable;
    phase Open, Closed;

    public class-manage bind (TcpServer~) {
        -arg host: string = "0.0.0.0";
        -arg port: int = 0;
        -arg backlog: int = 128;
        return new TcpServer;
    }

    public port (int) => 0;
    public isOpen (bool) => false;
    public phase Open accept (TcpSocket~) { -arg timeoutMs: int = 0; return new TcpSocket; }
    public phase Open close => phase = Closed;
    destructor {}
}

/// Cross-platform TLS 1.2/1.3 client socket backed by OpenSSL with SNI and optional certificate verification.
*native
*no-gc
public scoped class TlsSocket {
    contract this public Closeable;
    phase Open, Closed;

    public class-manage connect (TlsSocket~) {
        -arg host: string;
        -arg port: int;
        -arg timeoutMs: int = 5000;
        -arg verifyPeer: bool = true;
        return new TlsSocket;
    }

    public isOpen (bool) => false;
    public phase Open send (int~) { -arg data: string; return 0; }
    public phase Open sendBytes (int~) { -arg data: ubyte[]; return 0; }
    public phase Open recv (string~) { -arg maxBytes: int = 4096; return ""; }
    public phase Open recvBytes (ubyte[]~) { -arg maxBytes: int = 4096; return []; }
    public phase Open close => phase = Closed;
    destructor {}
}

/// Datagram received from a `UdpSocket` containing payload bytes, UTF-8 text view, and sender endpoint.
public class UdpPacket {
    public field data: ubyte[] = [];
    public field text: string = "";
    public field host: string = "";
    public field port: int = 0;

    constructor {
        -arg data: ubyte[] = [];
        -arg text: string = "";
        -arg host: string = "";
        -arg port: int = 0;
        this.data = data;
        this.text = text;
        this.host = host;
        this.port = port;
    }
}

/// Cross-platform UDP datagram socket supporting sendTo/recvFrom with poll timeout.
*native
*no-gc
public scoped class UdpSocket {
    contract this public Closeable;
    phase Open, Closed;

    public class-manage bind (UdpSocket~) {
        -arg host: string = "0.0.0.0";
        -arg port: int = 0;
        return new UdpSocket;
    }

    public port (int) => 0;
    public isOpen (bool) => false;
    public phase Open sendTo (int~) { -arg host: string; -arg port: int; -arg data: string; return 0; }
    public phase Open sendBytesTo (int~) { -arg host: string; -arg port: int; -arg data: ubyte[]; return 0; }
    public phase Open recvFrom (UdpPacket~) { -arg maxBytes: int = 4096; -arg timeoutMs: int = 5000; return new UdpPacket; }
    public phase Open close => phase = Closed;
    destructor {}
}

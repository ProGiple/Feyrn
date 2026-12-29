// test {"ref": "§29", "out": "2\n-3\n531\n", "modes": ["vm", "fbc"]}
*packed
frame Header {
    field d: sbit[6] = -3;
    field code: bit[10] = 531;
}
class Probe {
    main {
        a = new Header;
        b: ubyte[] = a.toBytes;
        Console.log <- b.len;
        v = Header.fromBytes <- b;
        Console.log <- v.d;
        Console.log <- v.code;
    }
}

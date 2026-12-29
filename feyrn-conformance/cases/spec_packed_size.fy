// test {"ref": "§29", "out": "3\n", "modes": ["vm", "fbc"]}
*packed
frame Header {
    field n: bit[9];
    field d: sbit[8];
}
class Probe {
    main {
        Console.log <- sizeOf(Header);
    }
}

// test {"ref": "§29", "out": "-11\n"}
class Probe {
    main {
        x: sbit[64] = -11;
        Console.log <- x;
    }
}

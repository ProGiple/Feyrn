// test {"ref": "§29", "out": "64\n"}
class Probe {
    main {
        x: bit[64] = 23;
        Console.log <- x.len;
    }
}

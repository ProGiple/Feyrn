// test {"ref": "FY-004", "out": "16\n", "probe": false}
class Probe {
    main {
        x: bit[0x10] = 1;
        Console.log <- x.len;
    }
}

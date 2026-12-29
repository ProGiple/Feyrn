// test {"ref": "FY-004", "out": "8\n", "probe": false}
class Probe {
    main {
        x: bit[0b1000] = 1;
        Console.log <- x.len;
    }
}

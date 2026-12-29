// test {"ref": "FY-004", "out": "16\n", "probe": false}
class Probe {
    main {
        x: bit[1_6] = 1;
        Console.log <- x.len;
    }
}

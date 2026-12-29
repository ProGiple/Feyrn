// test {"ref": "FY-005", "out": "8\n", "probe": true}
class Probe {
    main {
        x: bit[2 ** 3] = 1;
        Console.log <- x.len;
    }
}

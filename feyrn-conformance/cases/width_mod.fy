// test {"ref": "FY-005", "out": "8\n", "probe": true}
class Probe {
    main {
        x: bit[17 % 9] = 1;
        Console.log <- x.len;
    }
}

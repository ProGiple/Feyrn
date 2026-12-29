// test {"ref": "FY-015", "out": "2\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 9;
        y: bit[4] = 1;
        x <<= y;
        Console.log <- x;
    }
}

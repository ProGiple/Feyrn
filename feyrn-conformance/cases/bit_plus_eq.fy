// test {"ref": "FY-015", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 15;
        y: bit[4] = 1;
        x += y;
        Console.log <- x;
    }
}

// test {"ref": "FY-015", "out": "-8\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: sbit[4] = 7;
        y: sbit[4] = 1;
        x += y;
        Console.log <- x;
    }
}

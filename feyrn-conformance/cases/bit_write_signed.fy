// test {"ref": "FY-014", "out": "-1\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: int = 15;
        x: sbit[4] = 0;
        x = v;
        Console.log <- x;
    }
}

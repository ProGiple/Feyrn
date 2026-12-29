// test {"ref": "FY-014", "out": "3\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: int = 19;
        x: bit[4] = v;
        Console.log <- x;
    }
}

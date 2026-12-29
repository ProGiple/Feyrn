// test {"ref": "FY-016", "out": "15\n0\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 15;
        old: int = x++;
        Console.log <- old;
        Console.log <- x;
    }
}

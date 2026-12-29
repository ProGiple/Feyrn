// test {"ref": "FY-016", "out": "15\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 0;
        x--;
        Console.log <- x;
    }
}

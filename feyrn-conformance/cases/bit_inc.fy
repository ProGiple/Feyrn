// test {"ref": "FY-016", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: bit[4] = 15;
        x++;
        Console.log <- x;
    }
}

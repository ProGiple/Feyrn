// test {"ref": "FY-051", "out": "8\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: (int, int) = (4, 8);
        Console.log <- v[0b1];
    }
}

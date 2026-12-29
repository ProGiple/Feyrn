// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    pick (int) {
        -arg x: int?;
        return x ?? 15;
    }
    main {
        Console.log <- pick <- 0;
    }
}

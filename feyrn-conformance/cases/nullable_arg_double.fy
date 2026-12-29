// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    pick (double) {
        -arg x: double?;
        return x ?? 15.0;
    }
    main {
        Console.log <- pick <- 0.0;
    }
}

// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    pick (long) {
        -arg x: long?;
        return x ?? 15L;
    }
    main {
        Console.log <- pick <- 0L;
    }
}

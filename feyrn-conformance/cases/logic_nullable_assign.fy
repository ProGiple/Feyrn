// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: int? = 0;
        v ?= 10;
        Console.log <- v ?? 42;
    }
}

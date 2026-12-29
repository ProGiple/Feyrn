// test {"ref": "FY-043", "out": "false\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: int? = 0;
        Console.log <- v == null;
    }
}

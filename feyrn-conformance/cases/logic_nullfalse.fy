// test {"ref": "FY-043", "out": "false\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        v: bool? = false;
        Console.log <- v ?? true;
    }
}

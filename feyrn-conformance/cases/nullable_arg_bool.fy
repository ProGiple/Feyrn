// test {"ref": "FY-043", "out": "false\n", "modes": ["vm", "fbc"]}
class Probe {
    pick (bool) {
        -arg x: bool?;
        return x ?? true;
    }
    main {
        Console.log <- pick <- false;
    }
}

// test {"ref": "FY-043", "out": "false\n", "modes": ["vm", "fbc"]}
class Value {
    public field x: bool? = false;
}
class Probe {
    main {
        v = new Value;
        Console.log <- v.x ?? true;
    }
}

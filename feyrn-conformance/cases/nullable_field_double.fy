// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Value {
    public field x: double? = 0.0;
}
class Probe {
    main {
        v = new Value;
        Console.log <- v.x ?? 15.0;
    }
}

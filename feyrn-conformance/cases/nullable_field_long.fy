// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Value {
    public field x: long? = 0L;
}
class Probe {
    main {
        v = new Value;
        Console.log <- v.x ?? 15L;
    }
}

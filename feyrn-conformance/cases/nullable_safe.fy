// test {"ref": "FY-043", "out": "0\n", "modes": ["vm", "fbc"]}
class Holder {
    public field v: int = 0;
}
class Probe {
    main {
        x: Holder? = new Holder;
        Console.log <- x?v ?? 1;
    }
}

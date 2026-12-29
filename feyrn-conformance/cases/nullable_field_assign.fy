// test {"ref": "FY-050", "out": "8\n", "modes": ["vm", "fbc"]}
class Holder {
    public field v: int? = null;
}
class Probe {
    main {
        x = new Holder;
        x.v ?= 8;
        Console.log <- x.v ?? 1;
    }
}

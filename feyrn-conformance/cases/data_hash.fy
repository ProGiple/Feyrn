// test {"ref": "FY-055", "out": "true\n", "modes": ["vm", "fbc"]}
*data
class Item {
    public field x: int = 7;
}
class Probe {
    main {
        a = new Item;
        b = new Item;
        Console.log <- a.hashCode == b.hashCode;
    }
}

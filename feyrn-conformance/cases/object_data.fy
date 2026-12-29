// test {"ref": "§22", "out": "5\n", "modes": ["vm", "fbc"]}
*data
class Item {
    public field x: int = 3;
}
class Probe {
    main {
        v = new Item;
        v.setX <- 5;
        Console.log <- v.getX;
    }
}

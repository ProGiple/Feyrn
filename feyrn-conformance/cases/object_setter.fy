// test {"ref": "§7", "out": "19\n", "modes": ["vm", "fbc"]}
class Probe {
    *setter
    public field age: int = 3;
    main {
        v = new Probe;
        v.setAge <- 19;
        Console.log <- v.age;
    }
}

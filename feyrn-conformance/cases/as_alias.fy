// test {"ref": "FY-022", "out": "make\n9\n", "modes": ["vm", "fbc"]}
class Box {
    public field n: int = 9;
}
class Probe {
    make (Box) {
        Console.log <- "make";
        return new Box;
    }
    main {
        if (make) as Box b {
            Console.log <- b.n;
        }
    }
}

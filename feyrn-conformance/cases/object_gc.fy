// test {"ref": "§20", "out": "10\n", "modes": ["vm", "fbc"]}
class Point {
    public field x: int = 10;
}
class Probe {
    main {
        v: Point = new Point;
        Feyrn.gc;
        Console.log <- v.x;
    }
}

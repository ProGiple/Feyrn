// test {"ref": "FY-052", "out": "7\n", "probe": false}
class Counter {
    public field a: int = 6;
}
class Probe {
    main {
        x = new Counter;
        x.a = x.a + 1;
        Console.log <- x.a;
    }
}

// test {"ref": "FY-052", "out": "7\n", "probe": true}
class Counter {
    public field a: int = 6;
}
class Probe {
    main {
        x = new Counter;
        x.a++;
        Console.log <- x.a;
    }
}

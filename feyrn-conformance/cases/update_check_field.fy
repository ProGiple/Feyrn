// test {"ref": "FY-052", "modes": ["check"]}
class Counter {
    public field a: int = 6;
}
class Probe {
    main {
        v = new Counter;
        v.a++;
    }
}

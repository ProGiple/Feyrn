// test {"ref": "FY-052", "modes": ["check"]}
class Counter {
    public field a: int = 6;
}
class Probe {
    main {
        v: int[] = [6];
        v[0] += 1;
    }
}

// test {"ref": "FY-021", "out": "1\n2\n", "modes": ["vm", "fbc"]}
class Probe {
    counter (int) {
        class-manage hits: int = 0;
        hits = hits + 1;
        return hits;
    }
    main {
        Console.log <- counter;
        Console.log <- counter;
    }
}

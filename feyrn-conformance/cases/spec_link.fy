// test {"ref": "§1", "out": "7\n", "modes": ["vm", "fbc"]}
class Probe {
    bump {
        link -arg n: int;
        n = n + 1;
    }
    main {
        v: int = 6;
        bump <- v;
        Console.log <- v;
    }
}

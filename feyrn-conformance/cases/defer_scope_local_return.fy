// test {"ref": "FY-054", "out": "5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        if true {
            n: int = 5;
            defer return Console.log <- n;
            return;
        }
    }
}

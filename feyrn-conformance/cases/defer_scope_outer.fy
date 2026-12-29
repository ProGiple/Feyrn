// test {"ref": "FY-054", "out": "5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        n: int = 5;
        if true {
            defer always Console.log <- n;
        }
    }
}

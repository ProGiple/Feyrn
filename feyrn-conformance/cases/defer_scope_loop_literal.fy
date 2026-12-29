// test {"ref": "FY-054", "out": "5\n5\n5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for i in 1..3 {
            defer always Console.log <- 5;
        }
    }
}

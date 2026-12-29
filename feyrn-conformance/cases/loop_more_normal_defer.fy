// test {"ref": "FY-054", "out": "1\n2\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for i in 1..3 {
            defer always Console.log <- i;
            if i == 2 {
                break;
            }
        }
    }
}

// test {"ref": "FY-009", "out": "65280\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- 0xFF_00U;
    }
}

// test {"out": "1234\n", "ref": "FY-028", "modes": ["vm", "fbc", "jit", "aot"]}
class Probe {
    main {
        Console.print <- 12;
        Console.log <- 34;
    }
}

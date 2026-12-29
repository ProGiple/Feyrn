// test {"ref": "FY-041", "out": "éfac\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- StringUtil.reverse <- "café";
    }
}

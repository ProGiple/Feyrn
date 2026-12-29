// test {"ref": "FY-041", "out": "тевирП\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- StringUtil.reverse <- "Привет";
    }
}

// test {"ref": "FY-041", "out": "B🌍A\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        Console.log <- StringUtil.reverse <- "A🌍B";
    }
}

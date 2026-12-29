// test {"ref": "§38 StringUtil", "out": "true\n"}
class Probe {
    main {
        Console.log <- StringUtil.isAlphaNumeric <- "A23";
    }
}

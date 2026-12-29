// test {"ref": "§38 StringUtil", "out": "x\n"}
class Probe {
    main {
        Console.log <- StringUtil.defaultIfBlank <- "   ", "x";
    }
}

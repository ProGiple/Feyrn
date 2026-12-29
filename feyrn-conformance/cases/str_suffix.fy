// test {"ref": "§38 StringUtil", "out": "a\n"}
class Probe {
    main {
        Console.log <- StringUtil.removeSuffix <- "abc", "bc";
    }
}

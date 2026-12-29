// test {"ref": "§38 StringUtil", "out": "--aa--\n"}
class Probe {
    main {
        Console.log <- StringUtil.center <- "aa", 6, "-";
    }
}

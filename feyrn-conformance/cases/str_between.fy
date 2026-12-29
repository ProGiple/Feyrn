// test {"ref": "§38 StringUtil", "out": "b\n"}
class Probe {
    main {
        Console.log <- StringUtil.substringBetween <- "a[b]c", "[", "]";
    }
}

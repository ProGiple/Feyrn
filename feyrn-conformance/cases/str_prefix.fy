// test {"ref": "§38 StringUtil", "out": "c\n"}
class Probe {
    main {
        Console.log <- StringUtil.removePrefix <- "abc", "ab";
    }
}

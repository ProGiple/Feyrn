// test {"ref": "§38 StringUtil", "out": "ab...\n"}
class Probe {
    main {
        Console.log <- StringUtil.truncate <- "abcdef", 5;
    }
}

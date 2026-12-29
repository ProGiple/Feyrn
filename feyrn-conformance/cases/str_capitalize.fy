// test {"ref": "§38 StringUtil", "out": "Abc\n"}
class Probe {
    main {
        Console.log <- StringUtil.capitalize <- "abc";
    }
}

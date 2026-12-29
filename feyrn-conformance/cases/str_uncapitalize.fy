// test {"ref": "§38 StringUtil", "out": "abc\n"}
class Probe {
    main {
        Console.log <- StringUtil.uncapitalize <- "Abc";
    }
}

// test {"ref": "§38 StringUtil", "out": "007\n"}
class Probe {
    main {
        Console.log <- StringUtil.padLeft <- "7", 3, "0";
    }
}

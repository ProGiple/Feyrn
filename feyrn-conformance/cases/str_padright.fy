// test {"ref": "§38 StringUtil", "out": "700\n"}
class Probe {
    main {
        Console.log <- StringUtil.padRight <- "7", 3, "0";
    }
}

// test {"ref": "§38 StringUtil", "out": "42\n"}
class Probe {
    main {
        Console.log <- StringUtil.parseInt <- "+42";
    }
}

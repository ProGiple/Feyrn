// test {"ref": "§38 StringUtil", "out": "-322\n"}
class Probe {
    main {
        Console.log <- StringUtil.parseLong <- " -322 ";
    }
}

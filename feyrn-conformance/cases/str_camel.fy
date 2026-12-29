// test {"ref": "§38 StringUtil", "out": "simpleTest\n"}
class Probe {
    main {
        Console.log <- StringUtil.snakeToCamel <- "simple_test";
    }
}

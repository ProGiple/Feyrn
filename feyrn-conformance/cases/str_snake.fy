// test {"ref": "§38 StringUtil", "out": "simple_test\n"}
class Probe {
    main {
        Console.log <- StringUtil.camelToSnake <- "simpleTest";
    }
}

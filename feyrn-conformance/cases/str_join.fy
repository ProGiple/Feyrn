// test {"ref": "§38 StringUtil", "out": "a-b-c\n"}
class Probe {
    main {
        Console.log <- StringUtil.join <- ["a", "b", "c"], "-";
    }
}

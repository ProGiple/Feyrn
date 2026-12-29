// test {"ref": "§37 Linux x64", "out": "11\n", "modes": ["vm", "fbc"]}
*target <- TargetOS.LINUX
class Flavor {
    public class-manage code (int) => 11;
}
*target <- TargetOS.WINDOWS
class Flavor {
    public class-manage code (int) => 22;
}
class Probe {
    main {
        Console.log <- Flavor.code;
    }
}

// test {"ref": "§5", "out": "Spring\n3\n", "modes": ["vm", "fbc"]}
enum Season {
    Spring;
    Summer;
    Autumn;
    Winter;
}
class Probe {
    main {
        Console.log <- Season.Spring.name;
        Console.log <- Season.Winter.ordinal;
    }
}

// test {"ref": "§21", "out": "5\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        x: int || bool = 5;
        if x as int n {
            Console.log <- n;
        }
    }
}

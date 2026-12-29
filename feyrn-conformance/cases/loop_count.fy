// test {"ref": "§5", "out": "2\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        n: int = for i in 1..5 {
            if i == 2 {
                break;
            }
        } Console.log <- n;
    }
}

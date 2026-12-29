// test {"ref": "§5", "out": "true\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        ran: bool = for i in 1..3 {
        } Console.log <- ran;
    }
}

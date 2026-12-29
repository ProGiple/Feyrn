// test {"ref": "§5", "out": "1\n3\n", "modes": ["vm", "fbc"]}
class Probe {
    main {
        for i in 1..3 {
            if i == 2 {
                proceed;
            } Console.log <- i;
        }
    }
}

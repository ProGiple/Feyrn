// test {"ref": "§23", "out": "first\nsecond\nsecond\nfourth\nrest\n", "modes": ["vm", "fbc"]}
class Probe {
    classify (string) {
        -arg n: int;
        return when n {
            1 => "first";
            2, 3 => "second";
            4..6 if n % 2 == 0 {
                that "fourth";
            };
            other => "rest";
        };
    }
    main {
        for i in 1..5 {
            Console.log <- classify <- i;
        }
    }
}

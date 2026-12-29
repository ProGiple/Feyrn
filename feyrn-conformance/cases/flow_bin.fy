// test {"ref": "FY-009", "modes": ["check"], "warning": "Condition is always false", "probe": true}
class Probe {
    inspect {
        -arg x: int;
        if x > 0b1010 {
            if x < 0b101 {
                Console.log <- x;
            }
        }
    }
    main {
        Console.log <- 1;
    }
}

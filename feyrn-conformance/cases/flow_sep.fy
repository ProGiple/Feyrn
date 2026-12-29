// test {"ref": "FY-009", "modes": ["check"], "warning": "Condition is always false", "probe": true}
class Probe {
    inspect {
        -arg x: int;
        if x > 1_0 {
            if x < 5 {
                Console.log <- x;
            }
        }
    }
    main {
        Console.log <- 1;
    }
}

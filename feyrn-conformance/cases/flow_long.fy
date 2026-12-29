// test {"ref": "FY-009", "modes": ["check"], "warning": "Condition is always false", "probe": true}
class Probe {
    inspect {
        -arg x: long;
        if x > 10L {
            if x < 5L {
                Console.log <- x;
            }
        }
    }
    main {
        Console.log <- 1;
    }
}

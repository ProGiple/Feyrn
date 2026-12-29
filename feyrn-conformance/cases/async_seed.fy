// test {"ref": "Random", "out": "true\n", "modes": ["vm", "fbc"]}
import feyrn.util.*;
class Probe {
    main {
        a = new Random <- 4321L;
        b = new Random <- 4321L;
        Console.log <- ((a.nextIntSeeded <- 100) == (b.nextIntSeeded <- 100));
    }
}

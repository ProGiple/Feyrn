// test {"ref": "Random", "out": "5\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Random.nextLong <- 5L, 5L;
    }
}

// test {"ref": "§38 Math", "out": "18\n", "probe": true}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Math.clamp <- 22, 8, 18;
    }
}

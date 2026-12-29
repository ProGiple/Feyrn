// test {"ref": "§38 Math", "out": "12.5\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Math.lerp <- 10.0, 20.0, 0.25;
    }
}

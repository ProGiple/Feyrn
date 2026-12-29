// test {"ref": "§38 Color", "out": "#FF00FF\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- 300.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}

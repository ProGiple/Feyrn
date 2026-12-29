// test {"ref": "§38 Color", "out": "#00FF00\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- 120.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}

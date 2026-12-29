// test {"ref": "§38 Color", "out": "#FF0000\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- 360.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}

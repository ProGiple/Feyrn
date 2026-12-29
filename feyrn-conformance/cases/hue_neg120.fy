// test {"ref": "§38 Color", "out": "#0000FF\n"}
import feyrn.util.*;
class Probe {
    main {
        c = Color.fromHsv <- -120.0, 1.0, 1.0;
        Console.log <- c.toHex;
    }
}

// test {"ref": "Uuid", "out": "true\n"}
import feyrn.util.*;
class Probe {
    main {
        Console.log <- Uuid.isValid <- " 550e8400-e29b-41d4-a716-446655440000 ";
    }
}

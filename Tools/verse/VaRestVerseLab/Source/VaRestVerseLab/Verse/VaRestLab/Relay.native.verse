# Relay sends value snapshots. Transport policy stays with VaRest.
relay_outcome<public> := enum:
    Pending
    Ready
    Failed
    Canceled
    Unknown

relay_reply<public> := struct<computes>:
    State<public>:relay_outcome
    Status<public>:int = 0
    Attempts<public>:int = 0
    Name<public>:string = ""
    Level<public>:int = 0
    Online<public>:logic = false

# FRelayOperations::EState codes. An unknown ticket cannot succeed.
RelayState<public>(Code:int)<computes>:relay_outcome =
    case (Code):
        1 => relay_outcome.Pending
        2 => relay_outcome.Ready
        3 => relay_outcome.Failed
        4 => relay_outcome.Canceled
        _ => relay_outcome.Unknown

HasProfile<public>(Reply:relay_reply)<computes>:logic =
    if (Reply.State = relay_outcome.Ready, Reply.Status = 200, Reply.Attempts > 0, Reply.Level > 0, Reply.Name.Length > 0):
        true
    else:
        false

Accept<public>(Code:int, StatusCode:int, Count:int, PlayerName:string, PlayerLevel:int)<computes>:logic =
    HasProfile(relay_reply{State := RelayState(Code), Status := StatusCode, Attempts := Count, Name := PlayerName, Level := PlayerLevel})

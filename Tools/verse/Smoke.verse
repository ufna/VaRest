# The host appends this script to the same contract used in the server package.
CheckRelay<public>(Profile:relay_reply, Retry:relay_reply, Stopped:relay_reply)<computes>:logic =
    if:
        HasProfile(Profile)?
        Profile.Attempts = 1
        Profile.Name = "Alex Demo"
        Profile.Level = 27
        Profile.Online?
        Retry.State = relay_outcome.Ready
        Retry.Status = 200
        Retry.Attempts = 2
        Stopped.State = relay_outcome.Canceled
    then:
        true
    else:
        false

# Small value-only entry points for the C++ test host. No VM references cross a tick.
Echo<public>(Value:int)<computes>:int = Value

Receive<public>(Code:int, StatusCode:int, Count:int, PlayerName:string, PlayerLevel:int, IsOnline:logic, RetryCode:int, RetryStatus:int, RetryCount:int, StopCode:int)<computes>:logic =
    Player := relay_reply{State := RelayState(Code), Status := StatusCode, Attempts := Count, Name := PlayerName, Level := PlayerLevel, Online := IsOnline}
    Retried := relay_reply{State := RelayState(RetryCode), Status := RetryStatus, Attempts := RetryCount}
    Canceled := relay_reply{State := RelayState(StopCode)}
    CheckRelay(Player, Retried, Canceled)

block:
    Profile := relay_reply{State := RelayState(2), Status := 200, Attempts := 1, Level := 27, Name := "Alex Demo", Online := true}
    Retry := relay_reply{State := RelayState(2), Status := 200, Attempts := 2}
    Stopped := relay_reply{State := RelayState(4)}
    Incomplete := relay_reply{State := RelayState(2), Status := 200, Attempts := 1, Level := 27}
    BadStatus := relay_reply{State := RelayState(2), Status := 401, Attempts := 1, Level := 27, Name := "Alex Demo"}
    if:
        Echo(42) = 42
        Receive(2, 200, 1, "Alex Demo", 27, true, 2, 200, 2, 4)?
        not Receive(2, 200, 1, "Alex Demo", 27, false, 2, 200, 2, 4)?
        not Receive(2, 200, 1, "Other", 27, true, 2, 200, 2, 4)?
        not Receive(2, 200, 1, "Alex Demo", 0, true, 2, 200, 2, 4)?
        RelayState(0) = relay_outcome.Unknown
        RelayState(999) = relay_outcome.Unknown
        RelayState(1) = relay_outcome.Pending
        RelayState(3) = relay_outcome.Failed
        not HasProfile(Incomplete)?
        not HasProfile(BadStatus)?
        CheckRelay(Profile, Retry, Stopped)?
        not CheckRelay(Profile, Profile, Stopped)?
        not CheckRelay(Profile, Retry, Profile)?
    then:
        Print("VAREST_VERSE_RESULT PASS")
    else:
        Exit(1)

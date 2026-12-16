# The script runs as PublicUser. Only the test module declares native functions.
block:
    # Speculative requests and cancellations must roll back together with their branch.
    if (GetPlayerProfile().Ticket < 0):
        Exit(1)
    Profile := GetPlayerProfile()
    Slow := relay_request{Ticket := SlowProbe()}
    Retry := relay_request{Ticket := RetryProbe()}
    Abandoned := GetPlayerProfile()
    CanceledBeforeTick := Abandoned.Cancel()
    if (Profile.Cancel()?, Profile.Ticket < 0):
        Exit(2)
    if:
        Profile.Ticket = 1
        StateCode(Profile.Ticket) = 1
        StateCode(-1) = 0
        CanceledBeforeTick?
        not Abandoned.Cancel()?
    then:
        Print("VAREST_NATIVE_ROLLBACK PASS")
    else:
        Exit(3)

    Player := Profile.Await()
    Retried := Retry.Await()
    Canceled := Slow.Cancel()
    Yield()
    Stopped := Slow.Await()
    Skipped := Abandoned.Await()
    if:
        HasProfile(Player)?
        Player.Attempts = 1
        Player.Level = 27
        Player.Name = "Alex Demo"
        Player.Online?
        Retried.State = relay_outcome.Ready
        Retried.Status = 200
        Retried.Attempts = 2
        Canceled?
        Stopped.State = relay_outcome.Canceled
        Skipped.State = relay_outcome.Canceled
        not Profile.Cancel()?
        not Slow.Cancel()?
        not CancelRequest(-1)?
    then:
        Print("VAREST_VERSE_NATIVE PASS")
    else:
        Exit(4)

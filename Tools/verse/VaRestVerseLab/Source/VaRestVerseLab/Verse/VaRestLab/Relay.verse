using { /Verse.org/Simulation }

profile_result<public> := struct:
    State<public>:int
    Status<public>:int
    AttemptCount<public>:int
    Error<public>:int
    Retryable<public>:logic
    Name<public>:string
    Level<public>:int
    Online<public>:logic

# Each native read returns a value. Failure contexts only inspect local values.
AwaitResult<public>(Ticket:int)<suspends>:profile_result =
    defer:
        Release(Ticket)
    loop:
        State := PollState(Ticket)
        if (State <> 1):
            return profile_result:
                State := State
                Status := HttpStatus(Ticket)
                AttemptCount := Attempts(Ticket)
                Error := ErrorKind(Ticket)
                Retryable := CanRetry(Ticket)
                Name := DisplayName(Ticket)
                Level := PlayerLevel(Ticket)
                Online := PlayerOnline(Ticket)
        Sleep(0.0)

GetPlayerProfile<public>()<suspends>:profile_result =
    AwaitResult(BeginProfile())

# Run once from a simulation entry point while Relay is listening on loopback.
Smoke<public>()<suspends>:logic =
    if (Echo(42) <> 42):
        return false
    Opened := OpenSession()
    if (not Opened?):
        return false
    defer:
        CloseSession()
    Profile := GetPlayerProfile()
    Retry := AwaitResult(BeginRetryProbe())
    Slow := BeginCancelProbe()
    WasCanceled := Cancel(Slow)
    Stopped := AwaitResult(Slow)
    if (Profile.State = 2, Profile.Level > 0, Retry.State = 2, Retry.AttemptCount = 2, WasCanceled?, Stopped.State = 4):
        return true
    false

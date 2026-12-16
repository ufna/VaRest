# Loaded alongside the existing relay_reply contract in the public caller.
using { /ufna.dev/Relay }

relay_request := class:
    Ticket:int

    Cancel()<transacts>:logic = CancelRequest(Ticket)

    Await()<suspends>:relay_reply =
        loop:
            Current := RelayState(StateCode(Ticket))
            if (Current <> relay_outcome.Pending):
                return relay_reply{
                    State := Current,
                    Status := HttpStatus(Ticket),
                    Attempts := AttemptCount(Ticket),
                    Name := ProfileName(Ticket),
                    Level := ProfileLevel(Ticket),
                    Online := ProfileOnline(Ticket)
                }
            Yield()

GetPlayerProfile()<transacts>:relay_request = relay_request{Ticket := BeginProfile()}

import XCTest
@testable import Mach5Core
@testable import Mach5Network

/// X51's agent with a model server of this test, which says what each test wants it to say.
final class AgentTests: DesktopTestCase {
    private typealias JSON = [String: Any]

    /// Answers the requests for messages one after another and keeps what was asked.
    private final class ModelServer {
        enum Reply { case events([String]), status(Int, String), silence }
        private(set) var server: WebServer!
        private let lock = NSLock()
        private var replies: [Reply], asked: [JSON] = [], heads: [String] = []
        var requests: [JSON] { lock.withLock { asked } }
        var requestHeads: [String] { lock.withLock { heads } }
        var remaining: Int { lock.withLock { replies.count } }

        init(models: String = #"{"data":[{"id":"small","context_length":100000}]}"#, _ replies: [Reply]) throws {
            self.replies = replies
            server = try WebServer { [unowned self] path, body, send in
                func answer(_ status: String, _ text: String) { send(WebServer.head(status, "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
                if path.contains("/models") { answer("200 OK", models); return }
                guard path.hasSuffix("/chat/completions") || path.hasSuffix("/messages") else { answer("404 Not Found", ""); return }
                let reply: Reply? = lock.withLock {
                    asked.append((try? JSONSerialization.jsonObject(with: body)) as? JSON ?? ["broken": String(decoding: body, as: UTF8.self)])
                    return self.replies.isEmpty ? nil : self.replies.removeFirst()
                }
                switch reply {
                case .events(let events):
                    send(WebServer.head("200 OK", "Content-Type: text/event-stream", "Transfer-Encoding: chunked"))
                    // In pieces that have nothing to do with the lines.
                    var rest = Data(events.map { "data: \($0)\n\n" }.joined().utf8)[...]
                    while !rest.isEmpty {
                        let piece = rest.prefix(37)
                        rest = rest.dropFirst(piece.count)
                        send(Data(String(piece.count, radix: 16).utf8) + Data("\r\n".utf8) + piece + Data("\r\n".utf8))
                    }
                    send(Data("0\r\n\r\n".utf8))
                case .status(let status, let text): answer("\(status) Something", text)
                case .silence: sleep(20)
                case nil: answer("500 Nothing Left", "{}")
                }
            }
        }
    }

    // What an OpenAI-compatible server sends.
    private static func json(_ value: Any) -> String { String(decoding: try! JSONSerialization.data(withJSONObject: value, options: [.sortedKeys]), as: UTF8.self) }
    private static func chunk(_ delta: JSON, finish: String? = nil) -> String { json(["choices": [["index": 0, "delta": delta, "finish_reason": finish as Any? ?? NSNull()]]]) }
    private static func says(_ text: String, tokens: Int = 100) -> ModelServer.Reply {
        .events(text.split(separator: " ", omittingEmptySubsequences: false).enumerated().map { chunk(["content": ($0.offset > 0 ? " " : "") + $0.element]) }
                + [chunk([:], finish: "stop"), json(["choices": [], "usage": ["prompt_tokens": tokens, "completion_tokens": 5]]), "[DONE]"])
    }
    private static func calls(_ calls: [(name: String, input: JSON)]) -> ModelServer.Reply {
        var events: [String] = []
        for (index, call) in calls.enumerated() {
            let input = json(call.input), half = input.index(input.startIndex, offsetBy: input.count / 2)
            events.append(chunk(["tool_calls": [["index": index, "id": "c\(index)", "type": "function", "function": ["name": call.name, "arguments": ""]]]]))
            for part in [input[..<half], input[half...]] { events.append(chunk(["tool_calls": [["index": index, "function": ["arguments": String(part)]]]])) }
        }
        return .events(events + [chunk([:], finish: "tool_calls"), "[DONE]"])
    }

    private func start() throws -> Mach5Computer {
        let gateway = Gateway(), computer = try startedComputer { $0.causeway.cable = gateway }
        _ = try outputInTime(of: "network wait; mkdir /Home/w; cd /Home/w", computer)
        return computer
    }

    private func toolResults(_ request: JSON) -> [String] { (request["messages"] as? [JSON] ?? []).filter { $0["role"] as? String == "tool" }.compactMap { $0["content"] as? String } }

    func testItWorksWithFilesAndCommands() throws {
        let server = try ModelServer([
            Self.calls([("write_file", ["path": "sub/note.txt", "content": "one\ntwo \"quoted\" \\ back\nthree\n"]), ("list_dir", [:])]),
            Self.calls([("read_file", ["path": "sub/note.txt"]), ("edit_file", ["path": "sub/note.txt", "old_string": "three", "new_string": "3 \u{e9}"]), ("edit_file", ["path": "sub/note.txt", "old_string": "o", "new_string": "0"])]),
            Self.calls([("bash", ["command": "cat sub/note.txt | wc -l; echo problem >&2; false"]), ("change_dir", ["path": "sub"]), ("bash", ["command": "ls"]), ("fly", [:]), ("read_file", ["path": "none"]), ("read_file", [:])]),
            Self.says("All of it is done.")
        ])
        let computer = try start()
        let shown = try outputInTime(of: "agent --yes -a http://10.0.51.1:\(server.server.port)/v1 -p 'Do \"it\"'; echo \"status $?\"", computer)
        XCTAssertTrue(shown.contains("All of it is done.") && shown.contains("status 0"), shown)
        XCTAssertTrue(try outputInTime(of: "cat /Home/w/sub/note.txt", computer).contains("one\ntwo \"quoted\" \\ back\n3 \u{e9}\n"))
        let requests = server.requests
        XCTAssertEqual(requests.count, 4)
        XCTAssertEqual(requests[0]["model"] as? String, "small")
        XCTAssertEqual((requests[0]["tools"] as? [JSON])?.count, 6)
        let first = try XCTUnwrap(requests[0]["messages"] as? [JSON])
        XCTAssertEqual(first.map { $0["role"] as? String }, ["system", "user"])
        XCTAssertEqual(first[1]["content"] as? String, "Do \"it\"")
        XCTAssertTrue((first[0]["content"] as? String)?.contains("The working directory is /Home/w.") == true)
        let results = toolResults(requests[3])
        XCTAssertEqual(results.count, 11, "\(results)")
        guard results.count == 11 else { return }
        XCTAssertEqual(results[0], "wrote 30 bytes to sub/note.txt")
        XCTAssertEqual(results[1], "sub/\n")
        XCTAssertEqual(results[2], "    1|one\n    2|two \"quoted\" \\ back\n    3|three\n")
        XCTAssertEqual(results[3], "replaced 1 occurrence(s) in sub/note.txt")
        XCTAssertTrue(results[4].hasPrefix("old_string matched 3 times"), results[4])
        XCTAssertTrue(results[5].contains("3") && results[5].contains("problem") && results[5].hasSuffix("[exit status: 1]"), results[5])
        XCTAssertEqual(results[6], "now in /Home/w/sub")
        XCTAssertEqual(results[7], "note.txt\n")
        XCTAssertEqual(results[8], "invalid input: unknown tool `fly`")
        XCTAssertEqual(results[9], "none: No such file or directory")
        XCTAssertEqual(results[10], "invalid input: missing field `path`")
        // Each call has its result, by the name it was given.
        let last = try XCTUnwrap(requests[3]["messages"] as? [JSON])
        XCTAssertEqual((last[2]["tool_calls"] as? [JSON])?.map { $0["id"] as? String }, ["c0", "c1"])
        XCTAssertEqual(last[3]["tool_call_id"] as? String, "c0")
    }

    func testItAsksBeforeItChangesAnything() throws {
        let server = try ModelServer([
            Self.calls([("write_file", ["path": "a", "content": "x"])]), Self.says("Then not."),
            Self.calls([("write_file", ["path": "b", "content": "x"])]), Self.says("Written."),
            Self.calls([("write_file", ["path": "c", "content": "x"])]), Self.says("No one there.")
        ])
        let computer = try start(), address = "http://10.0.51.1:\(server.server.port)/v1"
        computer.console.type("agent -a \(address)\n")
        try wait(for: "\n> ", computer)
        for (words, question, answer, end) in [("first", "Allow?", "n", "Then not."), ("second", "Allow?", "y", "Written.")] {
            computer.console.type(words + "\n")
            try wait(for: question, computer)
            computer.console.type(answer + "\n")
            try wait(for: end, computer)
        }
        computer.console.type("/quit\n")
        XCTAssertTrue(try outputInTime(of: "echo out; ls /Home/w", computer).contains("b\n"))
        XCTAssertFalse(try outputInTime(of: "ls /Home/w", computer).contains("a\n"))
        XCTAssertEqual(toolResults(server.requests[1]), ["permission denied: user declined `write_file`"])
        // The second request had the first with it.
        XCTAssertEqual((server.requests[2]["messages"] as? [JSON])?.compactMap { $0["role"] as? String }, ["system", "user", "assistant", "tool", "assistant", "user"])
        // With nobody to ask it does not do it.
        _ = try outputInTime(of: "echo | agent -a \(address) -p third", computer)
        XCTAssertTrue(toolResults(server.requests[5]).first?.hasPrefix("permission denied: `write_file` changes things") == true)
        XCTAssertFalse(try outputInTime(of: "ls /Home/w", computer).contains("c\n"))
    }

    func testProblemsAreTriedAgainOrTold() throws {
        let server = try ModelServer([
            .status(503, #"{"error":{"message":"busy"}}"#), .status(429, "slow down"), Self.says("At last."),
            .status(401, #"{"error":{"type":"auth","message":"who are you"}}"#),
            .events([Self.chunk(["content": "Half an"]), #"{"error":{"message":"it broke"}}"#]),
            .events(["this is no JSON"]),
            .events([Self.chunk(["tool_calls": [["index": 0, "id": "x", "function": ["name": "bash", "arguments": "{\"comm"]]]]), Self.chunk([:], finish: "length")])
        ])
        let computer = try start(), agent = "agent --yes -a http://10.0.51.1:\(server.server.port)/v1 -p go; echo \"status $?\""
        let first = try outputInTime(of: agent, computer)
        XCTAssertTrue(first.contains("503: busy; trying again") && first.contains("429: slow down") && first.contains("At last.") && first.contains("status 0"), first)
        for wanted in ["401: who are you (the key", "it broke", "not JSON", "the answer was too long and broke off within a bash call"] {
            let text = try outputInTime(of: agent, computer)
            XCTAssertTrue(text.contains(wanted) && text.contains("status 1"), text)
        }
        XCTAssertEqual(server.remaining, 0)
        let refused = try outputInTime(of: "agent -a http://10.0.51.1:1/v1 -m m -p go", computer)
        XCTAssertTrue(refused.contains("Connection refused"), refused)
    }

    func testControlCStopsAnAnswerAndACommand() throws {
        let server = try ModelServer([.silence, Self.calls([("bash", ["command": "echo begun; sleep 600"])]), Self.says("Still here.")])
        let computer = try start()
        computer.console.type("agent --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        try wait(for: "\n> ", computer)
        computer.console.type("wait\n")
        try wait(until: { server.requests.count == 1 }, computer)
        computer.console.type("\u{3}")
        try wait(for: "[interrupted]", computer)
        computer.console.type("sleep\n")
        try wait(for: "[bash", computer)
        for _ in 0..<40 { try step(computer) }
        computer.console.type("\u{3}")
        try wait(for: "[interrupted]", computer)
        computer.console.type("and now\n")
        try wait(for: "Still here.", computer)
        computer.console.type("/quit\n")
        XCTAssertFalse(try outputInTime(of: "ps", computer).contains(" sleep"), "the command goes on")
        XCTAssertEqual(toolResults(try XCTUnwrap(server.requests.last)).first?.hasPrefix("Interrupted by user"), true)
    }

    /// In a Terminal of the desktop the agent has the whole screen.
    func testItsScreenInATerminal() throws {
        let server = try ModelServer([
            Self.calls([("write_file", ["path": "/Home/w/a", "content": "x"])]), Self.says("Then not."),
            Self.calls([("write_file", ["path": "/Home/w/b", "content": "x"])]), Self.says("Written \u{2713}."),
            .silence, Self.says("Still here.")
        ])
        let computer = try start()
        _ = try outputInTime(of: "chmod 777 /Home/w", computer)
        func type(_ text: String) throws { try computer.typeOnKeyboard(text); for _ in 0..<60 { try step(computer) } }
        func asked(_ count: Int) throws { try wait(until: { server.requests.count == count }, computer); for _ in 0..<100 { try step(computer) } }
        try type("echo mine; agent --tui -a http://10.0.51.1:\(server.server.port)/v1\n")
        for _ in 0..<200 { try step(computer) }
        try type("first\n")
        try asked(1)
        try type("n")
        try asked(2)
        // The second is sent by itself when the first is done, and its line has two rows.
        try type("second")
        computer.input.key(usage: 0x28, down: true, modifiers: 4)
        computer.input.key(usage: 0x28, down: false, modifiers: 4)
        try type("line\n")
        try asked(3)
        try type("y")
        try asked(4)
        try type("wait\n")
        try asked(5)
        try press(0x29, computer)       // Escape
        for _ in 0..<60 { try step(computer) }
        try type("go on\n")
        try asked(6)
        try type("/quit\n")
        try type("echo mine again\n")
        try computer.run(Mach5Computer.coreFrequency)
        let requests = server.requests
        XCTAssertEqual(toolResults(requests[1]), ["permission denied: user declined `write_file`"])
        XCTAssertEqual((requests[2]["messages"] as? [JSON])?.last?["content"] as? String, "second\nline")
        XCTAssertEqual((requests[5]["messages"] as? [JSON])?.last?["content"] as? String, "go on")
        let files = try outputInTime(of: "ls /Home/w", computer)
        XCTAssertTrue(files.contains("b\n") && !files.contains("a\n"), files)
        // The serial console has no screen to give.
        let refused = try outputInTime(of: "agent --tui -a http://10.0.51.1:\(server.server.port)/v1; echo \"status $?\"", computer)
        XCTAssertTrue(refused.contains("needs the whole screen") && refused.contains("status 1"), refused)
        // The Terminal is as it was before.
        let text = try outputInTime(of: "cat /Home/.desktop/Terminals/1", computer)
        XCTAssertTrue(text.contains("\nmine\n") && text.contains("\nmine again\n") && !text.contains("Still here."), text)
    }

    func testALongConversationIsSummarized() throws {
        let server = try ModelServer([Self.says("First answer.", tokens: 90_000), Self.says("They said hello and I answered."), Self.says("Second answer.")])
        let computer = try start()
        computer.console.type("agent -a http://10.0.51.1:\(server.server.port)/v1\n")
        try wait(for: "\n> ", computer)
        computer.console.type("hello\n")
        try wait(for: "First answer.", computer)
        computer.console.type("again\n")
        try wait(for: "Second answer.", computer)
        computer.console.type("/quit\n")
        XCTAssertEqual(server.requests.count, 3)
        XCTAssertNil(server.requests[1]["tools"])
        let messages = try XCTUnwrap(server.requests[2]["messages"] as? [JSON]).compactMap { $0["content"] as? String }
        XCTAssertEqual(messages.count, 4)
        XCTAssertTrue(messages[1].hasSuffix("They said hello and I answered."))
        XCTAssertEqual(messages[3], "again")
    }

    func testItSpeaksAnthropicsWayToo() throws {
        func event(_ value: JSON) -> String { Self.json(value) }
        let server = try ModelServer(models: #"{"data":[{"id":"claude-sonnet-5","max_input_tokens":200000,"max_tokens":64000}]}"#, [
            .events([event(["type": "message_start", "message": ["usage": ["input_tokens": 9]]]), event(["type": "ping"]),
                     event(["type": "content_block_start", "index": 0, "content_block": ["type": "thinking", "thinking": ""]]),
                     event(["type": "content_block_delta", "index": 0, "delta": ["type": "thinking_delta", "thinking": "SECRET"]]),
                     event(["type": "content_block_start", "index": 1, "content_block": ["type": "text", "text": ""]]),
                     event(["type": "content_block_delta", "index": 1, "delta": ["type": "text_delta", "text": "Let me look."]]),
                     event(["type": "content_block_start", "index": 2, "content_block": ["type": "tool_use", "id": "toolu_1", "name": "list_dir", "input": [:] as JSON]]),
                     event(["type": "content_block_delta", "index": 2, "delta": ["type": "input_json_delta", "partial_json": "{\"path\": \"/Ho"]]),
                     event(["type": "content_block_delta", "index": 2, "delta": ["type": "input_json_delta", "partial_json": "me/w\"}"]]),
                     event(["type": "message_delta", "delta": ["stop_reason": "tool_use"], "usage": ["output_tokens": 7]]), event(["type": "message_stop"])]),
            .events([event(["type": "content_block_start", "index": 0, "content_block": ["type": "text", "text": ""]]),
                     event(["type": "content_block_delta", "index": 0, "delta": ["type": "text_delta", "text": "Nothing there."]]),
                     event(["type": "message_delta", "delta": ["stop_reason": "end_turn"], "usage": ["output_tokens": 3]])])
        ])
        let computer = try start()
        _ = try outputInTime(of: "mkdir /.agentiloop /Home/.agentiloop; echo 'ANTHROPIC_API_KEY=\"sk-test\"' > $HOME/.agentiloop/env; echo ANTHROPIC_BASE_URL=http://10.0.51.1:\(server.server.port) >> $HOME/.agentiloop/env", computer)
        let shown = try outputInTime(of: "agent -p look", computer)
        XCTAssertTrue(shown.contains("Let me look.") && shown.contains("Nothing there.") && !shown.contains("SECRET"), shown)
        guard server.requests.count == 2 else { return XCTFail("\(server.requests.count) requests: \(shown)") }
        let request = server.requests[1], messages = try XCTUnwrap(request["messages"] as? [JSON])
        XCTAssertEqual(request["model"] as? String, "claude-sonnet-5")
        XCTAssertEqual(messages.map { $0["role"] as? String }, ["user", "assistant", "user"])
        let calls = try XCTUnwrap(messages[1]["content"] as? [JSON]), results = try XCTUnwrap(messages[2]["content"] as? [JSON])
        XCTAssertEqual(calls.map { $0["type"] as? String }, ["text", "tool_use"])
        XCTAssertEqual((calls[1]["input"] as? JSON)?["path"] as? String, "/Home/w")
        XCTAssertEqual(results[0]["tool_use_id"] as? String, "toolu_1")
        XCTAssertNotNil(results[0]["cache_control"])
        XCTAssertNotNil((request["tools"] as? [JSON])?[0]["input_schema"])
    }
}

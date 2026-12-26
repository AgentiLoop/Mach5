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

        init(models: String = #"{"data":[{"id":"small","context_length":100000}]}"#, one: String = "{}", _ replies: [Reply]) throws {
            self.replies = replies
            server = try WebServer(givesHeads: true) { [unowned self] head, body, send in
                func answer(_ status: String, _ text: String) { send(WebServer.head(status, "Content-Length: \(text.utf8.count)") + Data(text.utf8)) }
                let path = String(head.split(separator: " ")[1]), route = path.split(separator: "?")[0]
                if path.contains("/models") { answer("200 OK", path.contains("/models/") ? one : models); return }
                guard route.hasSuffix("/chat/completions") || route.hasSuffix("/messages") || route.hasSuffix("/responses") else { answer("404 Not Found", ""); return }
                let reply: Reply? = lock.withLock {
                    asked.append((try? JSONSerialization.jsonObject(with: body)) as? JSON ?? ["broken": String(decoding: body, as: UTF8.self)])
                    heads.append(head)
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
        XCTAssertEqual((requests[0]["tools"] as? [JSON])?.count, 11)
        let first = try XCTUnwrap(requests[0]["messages"] as? [JSON])
        XCTAssertEqual(first.map { $0["role"] as? String }, ["system", "user"])
        XCTAssertEqual(first[1]["content"] as? String, "Do \"it\"")
        XCTAssertTrue((first[0]["content"] as? String)?.contains("The working directory is /Home/w.") == true)
        let results = toolResults(requests[3])
        XCTAssertEqual(results.count, 11, "\(results)")
        guard results.count == 11 else { return }
        XCTAssertEqual(results[0], "wrote 30 bytes to /Home/w/sub/note.txt")
        XCTAssertEqual(results[1], "sub/\n")
        XCTAssertEqual(results[2], "    1|one\n    2|two \"quoted\" \\ back\n    3|three\n")
        XCTAssertEqual(results[3], "replaced 1 occurrence(s) in /Home/w/sub/note.txt")
        XCTAssertTrue(results[4].hasPrefix("old_string matched 3 times"), results[4])
        XCTAssertTrue(results[5].contains("3") && results[5].contains("problem") && results[5].hasSuffix("[exit status: 1]"), results[5])
        XCTAssertEqual(results[6], "working directory is now /Home/w/sub")
        XCTAssertEqual(results[7], "note.txt\n")
        XCTAssertEqual(results[8], "invalid input: unknown tool `fly`")
        XCTAssertEqual(results[9], "none: No such file or directory")
        XCTAssertEqual(results[10], "invalid input: missing field `path`")
        // Each call has its result, by the name it was given.
        let last = try XCTUnwrap(requests[3]["messages"] as? [JSON])
        XCTAssertEqual((last[2]["tool_calls"] as? [JSON])?.map { $0["id"] as? String }, ["c0", "c1"])
        XCTAssertEqual(last[3]["tool_call_id"] as? String, "c0")
    }

    func testChangesLineByLineHaveTheirColours() throws {
        let server = try ModelServer([Self.calls([("write_file", ["path": "a", "content": "one\ntwo\n"]), ("edit_file", ["path": "a", "old_string": "two", "new_string": "2"])]), Self.says("Done.")])
        let shown = try outputInTime(of: "TERM=xterm agent --yes -a http://10.0.51.1:\(server.server.port)/v1 go", try start())
        XCTAssertTrue(shown.contains("   ✓ replaced 1 occurrence(s) in /Home/w/a\n   ⎿ a: Added 1 line, removed 1 line\n\u{1b}[2m    1   one\u{1b}[0m\n"), shown)
        XCTAssertTrue(shown.contains("\u{1b}[48;2;75;18;18m\u{1b}[38;2;255;123;114m    2 - two\u{1b}[K\u{1b}[0m\n\u{1b}[48;2;18;61;22m\u{1b}[38;2;126;231;135m    2 + 2\u{1b}[K"), shown)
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
        XCTAssertTrue(first.contains("[retry 1/3 in 1 s: openai 503: busy]") && first.contains("[retry 2/3 in 2 s: openai 429: slow down]") && first.contains("At last.") && first.contains("status 0"), first)
        for wanted in ["openai 401 (auth): who are you (the key", "it broke", "not JSON", "the answer was too long and broke off within a bash call"] {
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

    /// A token of `claude setup-token` goes as Claude Code sends it, as in AgentiLoop.
    func testATokenOfClaudeCode() throws {
        func event(_ value: JSON) -> String { Self.json(value) }
        let server = try ModelServer(models: #"{"data":[{"id":"claude-sonnet-5","max_input_tokens":200000,"max_tokens":64000}]}"#, [
            .events([event(["type": "content_block_start", "index": 0, "content_block": ["type": "text", "text": ""]]),
                     event(["type": "content_block_delta", "index": 0, "delta": ["type": "text_delta", "text": "Hello there."]]),
                     event(["type": "message_delta", "delta": ["stop_reason": "end_turn"], "usage": ["output_tokens": 3]])])
        ])
        let computer = try start()
        _ = try outputInTime(of: "mkdir $HOME/.agentiloop; echo 'ANTHROPIC_OAUTH_TOKEN=sk-ant-oat01-test' > $HOME/.agentiloop/env; echo ANTHROPIC_BASE_URL=http://10.0.51.1:\(server.server.port) >> $HOME/.agentiloop/env", computer)
        let shown = try outputInTime(of: "agent hello", computer)
        XCTAssertTrue(shown.contains("Hello there."), shown)
        let head = try XCTUnwrap(server.requestHeads.first), system = try XCTUnwrap(server.requests.first?["system"] as? [JSON])
        for line in ["Authorization: Bearer sk-ant-oat01-test", "anthropic-beta: claude-code-20250219,oauth-2025-04-20,", "User-Agent: claude-cli/2.1.999 (external, cli)", "x-app: cli"] { XCTAssertTrue(head.contains(line), head) }
        XCTAssertFalse(head.contains("x-api-key"), head)
        XCTAssertEqual(system.count, 3)
        XCTAssertTrue((system[0]["text"] as? String)?.hasPrefix("x-anthropic-billing-header:") == true)
        XCTAssertEqual(system[1]["text"] as? String, "You are Claude Code, Anthropic's official CLI for Claude.")
        XCTAssertNotNil(system[2]["cache_control"])
    }

    /// A JSON web token that says only these claims.
    private static func webToken(_ claims: JSON) -> String {
        func part(_ data: Data) -> String { data.base64EncodedString().replacingOccurrences(of: "+", with: "-").replacingOccurrences(of: "/", with: "_").replacingOccurrences(of: "=", with: "") }
        return part(Data(#"{"alg":"none"}"#.utf8)) + "." + part(try! JSONSerialization.data(withJSONObject: claims)) + ".signature"
    }

    /// The ChatGPT plan by the tokens of `codex login`: refreshed when they end or are refused, and written back.
    func testTheChatGPTPlanOfCodex() throws {
        func item(_ index: Int, _ value: JSON) -> String { Self.json(["type": "response.output_item.done", "output_index": index, "item": value]) }
        let old = Self.webToken(["exp": 1]), new = Self.webToken(["exp": 4102444800, "https://api.openai.com/auth": ["chatgpt_account_id": "account-2"]])
        let server = try ModelServer(models: #"{"models":[{"slug":"gpt-hidden","visibility":"hide","priority":0},{"slug":"gpt-9-codex","display_name":"GPT-9 Codex","visibility":"list","priority":1,"context_window":200000}]}"#, [
            .status(401, #"{"detail":"expired"}"#),
            .events([item(0, ["type": "message", "content": [["type": "output_text", "text": "Done with the plan."]]]), Self.json(["type": "response.completed", "response": ["usage": ["input_tokens": 20, "output_tokens": 4]]])])
        ])
        let refreshes = try WebServer { path, _, send in
            let text = Self.json(["access_token": new, "refresh_token": "refresh-2", "id_token": "identity-2"])
            send(WebServer.head(path == "/oauth/token" ? "200 OK" : "404 Not Found", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try start()
        let auth = Self.json(["OPENAI_API_KEY": NSNull(), "last_refresh": "kept", "tokens": ["access_token": old, "refresh_token": "refresh-1", "account_id": "account-1", "id_token": "identity-1"]])
        _ = try outputInTime(of: "mkdir $HOME/.codex; echo '\(auth)' > $HOME/.codex/auth.json", computer)
        let shown = try outputInTime(of: "AGENTILOOP_CODEX_URL=http://10.0.51.1:\(server.server.port) AGENTILOOP_CODEX_TOKEN_URL=http://10.0.51.1:\(refreshes.port)/oauth/token agent --provider codex hello", computer)
        XCTAssertTrue(shown.contains("Done with the plan."), shown)
        // Once because it had ended, once more because the server refused it.
        let asked = refreshes.receivedBodies.compactMap { (try? JSONSerialization.jsonObject(with: $0)) as? JSON }
        XCTAssertEqual(asked.count, 2)
        XCTAssertEqual(asked.first?["grant_type"] as? String, "refresh_token")
        XCTAssertEqual(asked.first?["refresh_token"] as? String, "refresh-1")
        XCTAssertEqual(asked.first?["client_id"] as? String, "app_EMoamEEZ73f0CkXaXp7hrann")
        guard server.requests.count == 2 else { return XCTFail("\(server.requests.count) requests: \(shown)") }
        let head = server.requestHeads[1], request = server.requests[1]
        for line in ["POST /responses?client_version=0.154.0 ", "Authorization: Bearer \(new)", "chatgpt-account-id: account-2", "openai-beta: responses=v1", "User-Agent: codex_cli_rs/0.154.0"] { XCTAssertTrue(head.contains(line), head) }
        XCTAssertEqual(request["model"] as? String, "gpt-9-codex")
        XCTAssertTrue((request["instructions"] as? String)?.hasPrefix("You are Codex, based on GPT-5.") == true)
        XCTAssertEqual((request["reasoning"] as? JSON)?["effort"] as? String, "medium")
        XCTAssertEqual(request["store"] as? Bool, false)
        XCTAssertNil(request["max_output_tokens"])
        let tools = try XCTUnwrap(request["tools"] as? [JSON])
        XCTAssertEqual(tools.last?["type"] as? String, "web_search")
        XCTAssertTrue(tools.contains { $0["name"] as? String == "apply_patch" })
        // Written back with all that was in it.
        let kept = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(try outputInTime(of: "cat $HOME/.codex/auth.json", computer).components(separatedBy: "\n").first { $0.hasPrefix("{") }!.utf8)) as? JSON)
        let tokens = try XCTUnwrap(kept["tokens"] as? JSON)
        XCTAssertEqual(kept["last_refresh"] as? String, "kept")
        XCTAssertTrue(kept["OPENAI_API_KEY"] is NSNull)
        XCTAssertEqual(tokens["access_token"] as? String, new)
        XCTAssertEqual(tokens["refresh_token"] as? String, "refresh-2")
        XCTAssertEqual(tokens["account_id"] as? String, "account-2")
        XCTAssertEqual(tokens["id_token"] as? String, "identity-2")
    }

    /// Runs the agent once with these replies; what it showed, and the results of the last request.
    private func run(_ computer: Mach5Computer, _ replies: [ModelServer.Reply], options: String = "--yes", request: String = "go") throws -> (shown: String, results: [String], server: ModelServer) {
        let server = try ModelServer(replies)
        let shown = try outputInTime(of: "agent \(options) -a http://10.0.51.1:\(server.server.port)/v1 -p '\(request)'; echo \"status $?\"", computer)
        return (shown, toolResults(server.requests.last ?? [:]), server)
    }

    func testItSearches() throws {
        let computer = try start()
        let files: [(String, String)] = [("src/a.c", "int main(void) {\n    return answer(42);\n}\n"), ("src/deep/b.h", "int answer(int);\n// Gr\u{f6}\u{df}e\n"), ("notes.md", "ANSWER: yes\nfoo-12\nfoo-x\n"),
                                         ("build/out.c", "answer\n"), ("src/keep.log", "answer\n"), ("src/other.log", "answer\n"), (".gitignore", "build/\n*.log\n!keep.log\n"), (".git/x.c", "answer\n")]
        func grep(_ pattern: String, _ more: JSON = [:]) -> (String, JSON) { ("grep", ["pattern": pattern].merging(more) { $1 }) }
        let searches: [(input: (String, JSON), wanted: String)] = [
            (("glob", ["pattern": "*.{c,h}"]), "src/a.c\nsrc/deep/b.h"), (("glob", ["pattern": "src/*.c"]), "src/a.c"), (("glob", ["pattern": "src/**/?.h"]), "src/deep/b.h"),
            (("glob", ["pattern": "*.log"]), "src/keep.log"), (("glob", ["pattern": "*.zip"]), "no matches"), (("glob", ["pattern": "*", "path": "none"]), "/Home/w/none does not exist"),
            (grep("answer"), "src/a.c:2:    return answer(42);\nsrc/deep/b.h:1:int answer(int);\nsrc/keep.log:1:answer"),
            (grep("^answer", ["case_insensitive": true]), "notes.md:1:ANSWER: yes\nsrc/keep.log:1:answer"), (grep("(?i)^ANSWER$"), "src/keep.log:1:answer"),
            (grep(#"foo-\d+$"#), "notes.md:2:foo-12"), (grep(#"\bfoo-(\d{2}|[a-y&&]+x)\b"#), "notes.md:2:foo-12"), (grep("(a|b|yes|no)+$", ["glob": "*.md"]), "notes.md:1:ANSWER: yes"),
            (grep("Gr..e"), "src/deep/b.h:2:// Gr\u{f6}\u{df}e"), (grep("[^a-z ]{3,}", ["path": "src/deep/b.h"]), "no matches"), (grep("(a*)*b*r"), ""),
            (grep("main", ["context": 1]), "src/a.c:1:int main(void) {\nsrc/a.c-2-    return answer(42);"), (grep("answer", ["max_results": 1]), "src/a.c:2:    return answer(42);\n\u{2026}[truncated at 1 matches; narrow the pattern or path, or raise max_results]"),
            (grep("a("), "invalid input: bad regex: a ) is missing"), (grep("*"), "invalid input: bad regex: nothing to repeat"), (grep("[z-a]"), "invalid input: bad regex: a range in [] is the wrong way round"),
            // As RE2 has them: letters as they are written, a letter by its number in eights, and what a class is not.
            (grep(#"\Qfoo-\E\d"#), "notes.md:2:foo-12"), (grep(#"\146oo-1"#), "notes.md:2:foo-12"), (grep(#"^[[:^digit:]]+\d\d$"#), "notes.md:2:foo-12"), (grep("^[[:print:]]+-x$"), "notes.md:3:foo-x")
        ]
        let (shown, results, _) = try run(computer, [Self.calls(files.map { ("write_file", ["path": $0.0, "content": $0.1]) }), Self.calls(searches.map { ($0.input.0, $0.input.1) }), Self.says("Found.")])
        XCTAssertTrue(shown.contains("Found."), shown)
        XCTAssertEqual(results.count, files.count + searches.count)
        for (search, result) in zip(searches, results.dropFirst(files.count)) where search.input.1["pattern"] as? String != "(a*)*b*r" { XCTAssertEqual(result, search.wanted, "\(search.input)") }
        // One that others need for ever for.
        XCTAssertTrue(results[files.count + 14].hasPrefix("src/a.c"), results[files.count + 14])
    }

    func testPatchesAreForModelsThatKnowThem() throws {
        let computer = try start()
        func patch(_ lines: String...) -> (String, JSON) { ("apply_patch", ["patch": (["*** Begin Patch"] + lines + ["*** End Patch"]).joined(separator: "\n")]) }
        let (_, results, server) = try run(computer, [
            Self.calls([("write_file", ["path": "a", "content": "one\ntwo  \nthree\nfour\nfive\n"]), ("write_file", ["path": "gone", "content": "x"])]),
            Self.calls([patch("*** Update File: a", "@@ one", " two", "-three", "+3", "+3.5", " four", "@@", "-five", "*** Add File: sub/new", "+fresh", "+", "*** Delete File: gone"),
                        patch("*** Update File: a", "*** Move to: b", "@@", "-one", "+1"),
                        patch("*** Add File: never", "+x", "*** Update File: b", "@@", "-not there"),
                        patch("*** Update File: none", "@@", "+x"), ("apply_patch", ["patch": "nothing"])]),
            Self.says("Patched.")
        ], options: "--yes -m gpt-test")
        XCTAssertTrue((server.requests[0]["tools"] as? [JSON] ?? []).contains { ($0["function"] as? JSON)?["name"] as? String == "apply_patch" })
        XCTAssertEqual(Array(results.dropFirst(2)), ["M a\nA sub/new\nD gone", "R a -> b", "b: hunk does not match:\nnot there", "cannot read none: No such file or directory", "patch must start with '*** Begin Patch'"])
        let files = try outputInTime(of: "cat b sub/new; ls", computer)
        XCTAssertTrue(files.contains("1\ntwo  \n3\n3.5\nfour\nfresh\n\n") && !files.contains("gone") && !files.contains("never"), files)
    }

    func testItReadsTheWeb() throws {
        let computer = try start()
        let web = try WebServer { path, _, send in
            func answer(_ status: String, _ kind: String, _ text: String, _ more: String = "X: y") { send(WebServer.head(status, "Content-Type: \(kind)", "Content-Length: \(text.utf8.count)", more) + Data(text.utf8)) }
            switch path {
            case "/a/old": answer("302 Found", "text/plain", "", "Location: page?x=1")
            case "/a/page?x=1": answer("200 OK", "text/html; charset=utf-8", "<!DOCTYPE html><title>T</title><script>if (a<b) no()</script><style>p{}</style><h1>Big &amp; bold</h1>\n<!-- no --><p>One   <b>two</b>&nbsp;&#8364;<br>x &lt; y</p><div></div><div></div><p>end &unknown;</p>")
            case "/json": answer("200 OK", "application/json", #"{"a":1}"#)
            case "/picture": answer("200 OK", "image/png", "xx")
            default: answer("404 Not Found", "text/plain", "")
            }
        }
        let root = "http://10.0.51.1:\(web.port)"
        let (_, results, _) = try run(computer, [Self.calls(["/a/old", "/json", "/picture", "/none"].map { ("web_fetch", ["url": root + $0]) } + [("web_fetch", ["url": "ftp://x"]), ("web_fetch", ["url": root + "/json", "max_chars": 3])]), Self.says("Read.")])
        XCTAssertEqual(results, ["\(root)/a/page?x=1 (200)\n\nT\nBig & bold\n\nOne two \u{20ac}\nx < y\n\nend &unknown;", "\(root)/json (200)\n\n{\"a\":1}", "unsupported content type image/png; web_fetch only reads text",
                                 "HTTP 404 for \(root)/none", "invalid input: only http and https URLs are supported, not \"ftp\"", "\(root)/json (200)\n\n{\"a\n\u{2026}[truncated at 3 characters]"])
    }

    func testASubAgentHasAConversationOfItsOwn() throws {
        let computer = try start()
        let (shown, results, server) = try run(computer, [
            Self.calls([("task", ["prompt": "Count the files.", "description": "counting"]), ("todo_write", ["todos": [["content": "Count", "status": "completed"], ["content": "Tell", "status": "in_progress"]]]), ("todo_write", ["todos": [["content": "x", "status": "maybe"]]])]),
            Self.calls([("list_dir", [:]), ("task", ["prompt": "again"])]), Self.says("There are none."), Self.says("None, it says.")
        ])
        XCTAssertTrue(shown.contains("None, it says.") && shown.contains("   ✓ There are none.\n   \n   [sub-agent"), shown)
        let own = try XCTUnwrap(server.requests[1]["messages"] as? [JSON])
        XCTAssertEqual(own.count, 2)
        XCTAssertEqual(own[1]["content"] as? String, "Count the files.")
        XCTAssertFalse((server.requests[1]["tools"] as? [JSON] ?? []).contains { ($0["function"] as? JSON)?["name"] as? String == "task" })
        XCTAssertEqual(toolResults(server.requests[2]), ["(the folder is empty)", "invalid input: unknown tool `task`"])
        XCTAssertTrue(results[0].hasPrefix("There are none.\n\n[sub-agent: 2 turn(s), 2 tool call(s)"), results[0])
        XCTAssertEqual(results[1], "todo list (1/2 done):\n[x] Count\n[~] Tell")
        XCTAssertTrue(results[2].contains("unknown status"), results[2])
    }

    func testAConversationGoesOnAndCanBeTakenBack() throws {
        let server = try ModelServer([
            Self.calls([("write_file", ["path": "a", "content": "first\n"])]), Self.says("Written once."),
            Self.calls([("edit_file", ["path": "a", "old_string": "first", "new_string": "second"]), ("write_file", ["path": "b", "content": "new"])]), Self.says("Changed."),
            Self.calls([("edit_file", ["path": "a", "old_string": "first", "new_string": "third"])]), Self.says("Changed again."),
            Self.says("I remember.")
        ])
        let computer = try start(), agent = "agent --yes -a http://10.0.51.1:\(server.server.port)/v1\n"
        func say(_ words: String, _ wanted: String) throws { computer.console.type(words + "\n"); try wait(for: wanted, computer) }
        computer.console.type(agent)
        try wait(for: "\n> ", computer)
        try say("one", "Written once.")
        try say("two", "Changed.")
        try say("/diff", "second")
        try say("/rewind", "2. two  (2 files changed)")
        try say("/retry", "Changed again.")
        // Before it was sent again, all that it had done was undone.
        let third = try XCTUnwrap(server.requests[4]["messages"] as? [JSON])
        XCTAssertEqual(third.map { $0["role"] as? String }, ["system", "user", "assistant", "tool", "assistant", "user"])
        XCTAssertEqual(third.last?["content"] as? String, "two")
        try say("/undo", "restored /Home/w/a")
        try say("/plan", "plan mode is on")
        try say("# always be brief", "noted in /Home/w/AGENTS.md")
        try say("/context", "last request")
        try say("/usage", "context: 100 of 100000 tokens (0%)")
        try say("/history ON", "one")
        try say("/export talk.md", "exported the conversation")
        try say("/status", "usage:         6 request(s)")
        try say("/resume 1", "): one")
        try say("/nonsense", "unknown command")
        computer.console.type("/quit\n")
        let files = try outputInTime(of: "cat a; ls; cat AGENTS.md", computer)
        XCTAssertTrue(files.contains("first\n") && !files.contains("b\n") && files.contains("- always be brief"), files)
        XCTAssertTrue(try outputInTime(of: "cat talk.md", computer).contains("# one\n\n- Session: "))
        XCTAssertTrue(try outputInTime(of: "cat talk.md", computer).contains("## You\n\none\n\n**Tool: `write_file`**"))
        // Another time it goes on with it.
        computer.console.type(agent)
        try wait(for: "Changed again.", computer)
        try say("three", "I remember.")
        computer.console.type("/quit\n")
        let last = try XCTUnwrap(server.requests.last?["messages"] as? [JSON])
        XCTAssertEqual(last.filter { $0["role"] as? String == "user" }.compactMap { $0["content"] as? String }, ["one", "two", "three"])
        XCTAssertTrue((last[0]["content"] as? String)?.contains("always be brief") == true)
        XCTAssertEqual(try outputInTime(of: "ls $HOME/.agentiloop/sessions", computer).components(separatedBy: ".json").count, 2)
    }

    func testFilesCommandsAndHooksOfTheUsers() throws {
        let computer = try start()
        let hooks = #"{"hooks":{"PreToolUse":[{"matcher":"bash","command":"cat > told; echo not that >&2; exit 2"}],"PostToolUse":[{"matcher":"write_*","command":"echo looked at $AGENTILOOP_TOOL; exit 2"}],"Stop":[{"command":"echo over > ended"}]}}"#
        _ = try run(computer, [Self.calls([("write_file", ["path": ".agentiloop/hooks.json", "content": hooks]), ("write_file", ["path": ".agentiloop/commands/look.md", "content": "# Look\nLook at $1, then $ARGUMENTS."]),
                                           ("write_file", ["path": "more.md", "content": "Imported."]), ("write_file", ["path": "CLAUDE.md", "content": "Be kind.\n@more.md\n"]), ("write_file", ["path": "x.txt", "content": "alpha\nbeta"])]), Self.says("Ready.")])
        _ = try outputInTime(of: "printf 'ab' > p.png || echo -n ab > p.png", computer)
        let server = try ModelServer([Self.calls([("bash", ["command": "echo hi"]), ("write_file", ["path": "y", "content": "z"])]), Self.says("Looked.")])
        computer.console.type("agent --new --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        try wait(for: "\n> ", computer)
        computer.console.type("/look @x.txt @p.png\n")
        try wait(for: "Looked.", computer)
        computer.console.type("/quit\n")
        let messages = try XCTUnwrap(server.requests[0]["messages"] as? [JSON]), parts = try XCTUnwrap(messages[1]["content"] as? [JSON])
        XCTAssertEqual(parts[0]["text"] as? String, "# Look\nLook at @x.txt, then @x.txt @p.png.\n\n<file path=\"x.txt\">\n   1\talpha\n   2\tbeta\n</file>")
        XCTAssertEqual((parts[1]["image_url"] as? JSON)?["url"] as? String, "data:image/png;base64,YWI=")
        XCTAssertTrue((messages[0]["content"] as? String)?.contains("Be kind.\n[imported from /Home/w/more.md]\nImported.") == true)
        XCTAssertEqual(toolResults(server.requests[1]), ["permission denied: blocked by a PreToolUse hook (`cat > told; echo not that >&2; exit 2`): not that", "wrote 1 bytes to /Home/w/y\n\n[PostToolUse hook `echo looked at $AGENTILOOP_TOOL; exit 2`]: looked at write_file"])
        let told = try outputInTime(of: "cat told ended", computer)
        XCTAssertTrue(told.contains(#"{"event":"PreToolUse","cwd":"/Home/w","tool":"bash","input":{"command":"echo hi"}}"#) && told.contains("over"), told)
    }

    func testToolsOfOtherServers() throws {
        let web = try WebServer { path, body, send in
            let asked = (try? JSONSerialization.jsonObject(with: body)) as? JSON ?? [:], method = asked["method"] as? String ?? ""
            let results: [String: JSON] = ["initialize": ["serverInfo": ["name": "Web", "version": "2"], "capabilities": ["tools": [:] as JSON]],
                                           "tools/list": ["tools": [["name": "add", "description": "Adds.", "inputSchema": ["type": "object", "properties": ["a": ["type": "integer"]]], "annotations": ["readOnlyHint": true]] as JSON]],
                                           "tools/call": ["content": [["type": "text", "text": "it is \(((asked["params"] as? JSON)?["arguments"] as? JSON)?["a"] ?? "?")"]]]]
            guard let result = results[method], let identifier = asked["id"] else { send(WebServer.head("202 Accepted", "Content-Length: 0")); return }
            let text = "event: message\ndata: {\"jsonrpc\":\"2.0\",\"method\":\"notifications/progress\"}\n\ndata: \(Self.json(["jsonrpc": "2.0", "id": identifier, "result": result]))\n\n"
            send(WebServer.head("200 OK", "Content-Type: text/event-stream", "Mcp-Session-Id: s1", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let script = """
        while read line; do case "$line" in
        *'"initialize"'*) echo '{"jsonrpc":"2.0","id":1,"result":{"serverInfo":{"name":"Shell"},"capabilities":{"tools":{},"prompts":{}}}}';;
        *tools/list*) echo '{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"say.hi"},{"name":"hello","description":"Says hello."}]}}';;
        *prompts/list*) echo '{"jsonrpc":"2.0","id":3,"result":{"prompts":[{"name":"ask","arguments":[{"name":"what","required":true},{"name":"how"}]}]}}';;
        *tools/call*) echo '{"jsonrpc":"2.0","method":"notifications/message"}'; echo '{"jsonrpc":"2.0","id":"4","result":{"isError":true,"content":[{"type":"text","text":"no hello"}]}}';;
        esac; done
        """
        let settings = Self.json(["mcpServers": ["shell": ["command": "sh", "args": ["${SCRIPT:-server.sh}"]] as JSON, "web": ["url": "http://10.0.51.1:\(web.port)/mcp"], "far": ["url": "http://example.com/mcp"], "off": ["command": "x", "disabled": true] as JSON]])
        let computer = try start()
        _ = try run(computer, [Self.calls([("write_file", ["path": "server.sh", "content": script]), ("write_file", ["path": ".mcp.json", "content": settings])]), Self.says("Ready.")])
        let (shown, results, server) = try run(computer, [Self.calls([("mcp_shell_hello", [:]), ("mcp_web_add", ["a": 7])]), Self.says("Used.")], options: "--allow-tool 'mcp_*'")
        XCTAssertTrue(shown.contains("Used.") && shown.contains("far") && shown.contains("plain HTTP is only allowed"), shown)
        let names = (server.requests[0]["tools"] as? [JSON] ?? []).compactMap { ($0["function"] as? JSON)?["name"] as? String }.filter { $0.hasPrefix("mcp") }
        XCTAssertEqual(names.sorted(), ["mcp_shell_hello", "mcp_web_add"])
        XCTAssertEqual(results, ["no hello", "it is 7"])
        XCTAssertFalse(try outputInTime(of: "ps", computer).contains("server.sh"), "the server goes on")
        computer.console.type("agent --new --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        try wait(for: "\n> ", computer)
        for (line, wanted) in [("/mcp", "/mcp__shell__ask <what> [how]"), ("/mcp__shell__ask", "missing required argument `what`. Usage: <what> [how]")] { computer.console.type(line + "\n"); try wait(for: wanted, computer) }
        computer.console.type("/quit\n")
    }

    func testWhatOtherProgramsAskItFor() throws {
        let computer = try start()
        let (text, _, _) = try run(computer, [Self.calls([("list_dir", [:])]), Self.says("The end.", tokens: 11)], options: "--json")
        let line = try XCTUnwrap(text.components(separatedBy: "\n").first { $0.hasPrefix("{") }), result = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(line.utf8)) as? JSON)
        XCTAssertEqual(result["result"] as? String, "The end.")
        XCTAssertEqual(result["is_error"] as? Bool, false)
        XCTAssertEqual((result["usage"] as? JSON)?["requests"] as? Int, 2)
        let (events, _, _) = try run(computer, [Self.calls([("bash", ["command": "echo x"])]), Self.says("Done.")], options: "--stream-json --deny-tool bash --yes")
        let kinds = events.components(separatedBy: "\n").compactMap { (try? JSONSerialization.jsonObject(with: Data($0.utf8)) as? JSON)?["type"] as? String }
        XCTAssertEqual(kinds, ["turn", "tool_call", "tool_result", "text_delta", "turn", "text", "done", "result"], events)
        XCTAssertTrue(events.contains("permission denied: user declined `bash`"), events)
        let planned = try run(computer, [Self.calls([("write_file", ["path": "z", "content": ""])]), Self.says("A plan.")], options: "--yes --plan")
        XCTAssertTrue(planned.results[0].contains("plan mode is on"), "\(planned.results)")
        let limited = try run(computer, [Self.calls([("list_dir", [:])])], options: "--max-turns 1")
        XCTAssertTrue(limited.shown.contains("stopped after 1 turns") && limited.shown.contains("status 1"), limited.shown)
    }

    func testSettingItUpTriesWhetherItWorks() throws {
        let server = try ModelServer(models: #"{"data":[{"id":"small"},{"id":"large"}]}"#, [Self.says("Hello.")])
        let computer = try start()
        computer.console.type("agent --setup\n")
        func answer(_ question: String, _ words: String) throws { try wait(for: question, computer); computer.console.type(words + "\n") }
        try answer("Choice [1]: ", "1")
        try answer("Address [", "http://10.0.51.1:1/v1")
        try answer("does not show): ", "")
        try answer("Try again?", "y")
        try answer("Choice [1]: ", "1")
        try answer("Address [", "http://10.0.51.1:\(server.server.port)/v1")
        try answer("does not show): ", "secret")
        try answer("Model [large]: ", "2")
        // And then it is there.
        try wait(for: "\n> ", computer)
        computer.console.type("/model\n")
        try answer("select [1-2]", "")
        computer.console.type("/quit\n")
        XCTAssertTrue(try outputInTime(of: "agent hello there", computer).contains("Hello."))
        XCTAssertEqual(server.requests[0]["model"] as? String, "small")
        XCTAssertEqual((server.requests[0]["messages"] as? [JSON])?.last?["content"] as? String, "hello there")
        XCTAssertTrue(try outputInTime(of: "agent --reset --yes; ls -a $HOME", computer).contains("as new"))
        XCTAssertFalse(try outputInTime(of: "ls -a $HOME", computer).contains(".agentiloop"))
    }

    /// The older kind of server, whose answers all come on one connection that stays open.
    func testAServerWithAStreamOfEvents() throws {
        let lock = NSLock()
        var waiting: [String] = []
        let web = try WebServer { path, body, send in
            if path == "/mcp/sse" {
                send(WebServer.head("200 OK", "Content-Type: text/event-stream", "Transfer-Encoding: chunked"))
                func event(_ text: String) { send(Data("\(String(text.utf8.count, radix: 16))\r\n\(text)\r\n".utf8)) }
                event("event: endpoint\ndata: /mcp/messages?s=1\n\n")
                for _ in 0..<1000 {
                    for text in lock.withLock({ defer { waiting = [] }; return waiting }) { event("event: message\ndata: \(text)\n\n") }
                    usleep(10_000)
                }
                return
            }
            let asked = (try? JSONSerialization.jsonObject(with: body)) as? JSON ?? [:], method = asked["method"] as? String ?? ""
            let results: [String: JSON] = ["initialize": ["capabilities": ["tools": [:] as JSON, "resources": [:] as JSON]], "tools/list": ["tools": [["name": "old"]]],
                                           "resources/list": ["resources": [["uri": "note://1", "name": "Note"]]], "resources/read": ["contents": [["text": "What is in it."]]],
                                           "tools/call": ["content": [["type": "image", "data": "abcd", "mimeType": "image/png"]]]]
            if path == "/mcp/messages?s=1", let result = results[method], let identifier = asked["id"] { lock.withLock { waiting.append(Self.json(["jsonrpc": "2.0", "id": identifier, "result": result])) } }
            send(WebServer.head("202 Accepted", "Content-Length: 0"))
        }
        let computer = try start()
        _ = try run(computer, [Self.calls([("write_file", ["path": ".mcp.json", "content": Self.json(["mcpServers": ["old": ["url": "http://10.0.51.1:\(web.port)/mcp/sse"]]])])]), Self.says("Ready.")])
        let (shown, results, _) = try run(computer, [Self.calls([("mcp_old_old", [:]), ("mcp_read_resource", ["server": "old", "uri": "note://1"])]), Self.says("Used.")])
        XCTAssertEqual(results, ["[image: image/png, 4 bytes base64]", "What is in it."], shown)
    }

    func testItsCommandsOnTheWholeScreen() throws {
        let server = try ModelServer([Self.calls([("write_file", ["path": "/Home/w/a", "content": "x\n"])]), Self.says("Written.")])
        let computer = try start()
        _ = try outputInTime(of: "chmod 777 /Home/w", computer)
        func type(_ text: String) throws { try computer.typeOnKeyboard(text); for _ in 0..<80 { try step(computer) } }
        try type("agent --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        for _ in 0..<200 { try step(computer) }
        try type("write\n")
        try wait(until: { server.requests.count == 2 }, computer)
        for _ in 0..<100 { try step(computer) }
        for command in ["/diff", "/status", "/context", "/help", "/copy", "/plan", "/rewind 1"] { try type(command + "\n") }
        try type("/setup\n")
        try type("9\n")
        try press(0x29, computer)       // Escape: not after all
        try type("/quit\n")
        try type("echo back\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertFalse(try outputInTime(of: "ls /Home/w", computer).contains("a\n"))
        XCTAssertEqual(try outputInTime(of: "cat /Home/.desktop/Clipboard", computer).contains("Written."), true)
        XCTAssertTrue(try outputInTime(of: "cat /Home/.desktop/Terminals/1", computer).contains("\nback\n"))
    }

    /// Answers in Markdown, files beside them, links and copying: read as a user would, by dragging over it.
    func testMarkdownAndChangedFilesOnTheWholeScreen() throws {
        let answer = "# Report\n\nSome **bold** words, `code` and [a link](http://10.0.51.1:1/x).\n\n1. one\n2. two\n   - inner\n\n| Name | Size |\n|---|---|\n| a.c | 12 |\n\n```c\nint x = 1; // one\n```\n"
        let server = try ModelServer([Self.calls([("write_file", ["path": "/Home/w/new.c", "content": "int a;\nint b;\n"]), ("read_file", ["path": "/Home/w/new.c"])]), Self.says(answer), Self.says("Short.")])
        let computer = try start()
        _ = try outputInTime(of: "chmod 777 /Home/w", computer)
        func type(_ text: String) throws { try computer.typeOnKeyboard(text); for _ in 0..<80 { try step(computer) } }
        try move("Terminal", toX: 170, y: 60, computer)       // clear of the menu
        var window = try window("Terminal", computer)
        try drag((window.right - 6, window.bottom - 6), (window.x + 20 + 9 * 116, window.y + 32 + 20 + 18 * 34), computer)
        window = try self.window("Terminal", computer)
        try type("agent --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        for _ in 0..<200 { try step(computer) }
        try type("go\n")
        try wait(until: { server.requests.count == 2 }, computer)
        for _ in 0..<150 { try step(computer) }
        func place(_ row: Int, _ column: Int) -> (Int, Int) { (window.x + 10 + 9 * column + 4, window.y + 32 + 10 + 18 * row + 9) }
        func copied(_ from: (Int, Int), _ to: (Int, Int)) throws -> [String] {
            try drag(place(from.0, from.1), place(to.0, to.1), computer)
            for _ in 0..<40 { try step(computer) }
            return try outputInTime(of: "cat /Home/.desktop/Clipboard; echo", computer).components(separatedBy: "\n").dropFirst().map { $0.trimmingCharacters(in: .whitespaces) }
        }
        let rows = (window.bottom - window.y - 32 - 20) / 18, columns = (window.right - window.x - 20) / 9
        XCTAssertGreaterThanOrEqual(columns, 100)
        let shown = try copied((0, 1), (rows - 5, 60)), text = shown.joined(separator: "\n")
        for wanted in ["✓ wrote 14 bytes to /Home/w/new.c", "⎿ w/new.c: Added 2 lines", "1 + int a;", "✓     1|int a;", "Report\n\nSome bold words, `code` and a link.\n\n1. one\n2. two\n• inner\n\n┌──────┬──────┐\n│ Name │ Size │\n├──────┼──────┤\n│ a.c  │ 12   │\n└──────┴──────┘\n\n▎c\n▎ int x = 1; // one"] {
            XCTAssertTrue(text.contains(wanted), "\(wanted) is not in:\n\(text)")
        }
        let beside = columns - columns * 2 / 5
        let files = try copied((0, beside + 1), (rows - 5, columns - 1)).joined(separator: "\n")
        XCTAssertTrue(files.contains("1 file changed +2 -0") && files.contains("2 + int b;"), files)
        // A click on the link starts a browser with it.
        // The code is in the last row; empty ones at the top were not copied.
        let line = rows - 5 - (try XCTUnwrap(shown.firstIndex { $0.hasPrefix("▎ int x") }) - (try XCTUnwrap(shown.firstIndex { $0.hasPrefix("Some bold") })))
        let column = 1 + "Some bold words, `code` and ".count + 2
        try click(place(line, column), computer)
        try wait(until: { (try? self.windows(computer).contains { !["Monitor", "Clock", "Terminal"].contains($0.title) }) == true }, computer)
        try click(place(rows / 2, columns - 2), computer)      // the browser covers the rest
        // Undone, the file is no longer in the list.
        try type("/undo\n")
        let after = try copied((0, beside + 1), (3, columns - 2)).joined(separator: "\n")
        XCTAssertFalse(after.contains("file changed"), after)
        computer.input.key(usage: 0x06, down: true, modifiers: 2)       // control-C
        computer.input.key(usage: 0x06, down: false, modifiers: 2)
        for _ in 0..<60 { try step(computer) }
        try type("echo out\n")
        try computer.run(Mach5Computer.coreFrequency)
        XCTAssertTrue(try outputInTime(of: "cat /Home/.desktop/Terminals/1", computer).contains("\nout\n"))
    }

    func testItRemembersWhatItWasStartedWith() throws {
        let server = try ModelServer(models: #"{"data":[{"id":"old","created":1},{"id":"new","created":2}]}"#, [Self.calls([("list_dir", [:])]), Self.calls([("list_dir", [:])]), Self.says("Alone."), Self.calls([("write_file", ["path": "no", "content": ""])]), Self.says("Planned.")])
        let computer = try start(), address = "http://10.0.51.1:\(server.server.port)"
        _ = try outputInTime(of: "mkdir $HOME/.agentiloop; echo ANTHROPIC_API_KEY=sk-none > $HOME/.agentiloop/env; echo ANTHROPIC_BASE_URL=http://10.0.51.1:1 >> $HOME/.agentiloop/env; echo OMLX_BASE_URL=\(address)/v1 >> $HOME/.agentiloop/env", computer)
        func converse(_ options: String, _ words: [(String, String)]) throws {
            computer.console.type("agent \(options)\n")
            try wait(for: "\n> ", computer)
            for (line, wanted) in words { computer.console.type(line + "\n"); try wait(for: wanted, computer) }
            computer.console.type("/quit\n")
        }
        try converse("--provider=omlx --max-turns 1 --compact-at=70000", [("go", "stopped after 1 turns"), ("/model old", "Using old.")])
        // Without any of that it is the same again: the server, the model, the limit, and the conversation.
        try converse("", [("on", "stopped after 1 turns")])
        XCTAssertEqual(server.requests.map { $0["model"] as? String }, ["new", "old"])
        XCTAssertEqual((server.requests[1]["messages"] as? [JSON])?.filter { $0["role"] as? String == "user" }.count, 2)
        let kept = try outputInTime(of: "cat $HOME/.agentiloop/settings.json; echo", computer)
        let line = try XCTUnwrap(kept.components(separatedBy: "\n").first { $0.hasPrefix("{") }), settings = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(line.utf8)) as? JSON), last = try XCTUnwrap(settings["last"] as? JSON)
        XCTAssertEqual(last["provider"] as? String, "omlx")
        XCTAssertEqual(last["max_turns"] as? Int, 1)
        XCTAssertEqual(last["compact_at"] as? Int, 70000)
        XCTAssertEqual((settings["models"] as? JSON)?["omlx"] as? String, "old")
        // What the environment says counts more. With another kind of server the conversation is another one.
        try converse("--provider anthropic", [("/model 99", "out of range [1-12]")])
        let alone = try outputInTime(of: "AGENTILOOP_PROVIDER=omlx AGENTILOOP_MODEL=new AGENTILOOP_APPEND_SYSTEM_PROMPT='Say little.' agent hello", computer)
        XCTAssertTrue(alone.contains("Alone."), alone)
        XCTAssertEqual(server.requests[2]["model"] as? String, "new")
        XCTAssertTrue(((server.requests[2]["messages"] as? [JSON])?.first?["content"] as? String)?.contains("Say little.") == true)
        let planned = try outputInTime(of: "echo plan it | AGENTILOOP_PLAN=1 AGENTILOOP_YES=1 agent --max-turns 2 -p omlx -", computer)
        XCTAssertTrue(planned.contains("Planned.") && toolResults(server.requests[4])[0].contains("plan mode is on"), planned)
        XCTAssertEqual((server.requests[3]["messages"] as? [JSON])?.last?["content"] as? String, "plan it")
        XCTAssertTrue(try outputInTime(of: "AGENTILOOP_MAX_RETRIES=x agent hello", computer).contains("usage:"))
        XCTAssertTrue(try outputInTime(of: "agent --provider codex hello", computer).contains("not signed in — run `codex login` first"))
    }

    func testOpenAIsResponses() throws {
        func item(_ index: Int, _ value: JSON) -> String { Self.json(["type": "response.output_item.done", "output_index": index, "item": value]) }
        let server = try ModelServer(models: #"{"data":[{"id":"gpt-9-2027-01-02"}]}"#, [
            .events([item(0, ["type": "reasoning", "id": "r"]), Self.json(["type": "response.output_text.delta", "output_index": 1, "delta": "Let me"]), Self.json(["type": "response.output_text.delta", "output_index": 1, "delta": " look."]),
                     item(1, ["type": "message", "content": [["type": "output_text", "text": "Let me look."]]]), item(2, ["type": "function_call", "id": "f", "call_id": "call_9", "name": "list_dir", "arguments": "{}"]),
                     Self.json(["type": "response.completed", "response": ["usage": ["input_tokens": 50, "output_tokens": 6, "input_tokens_details": ["cached_tokens": 40]]]])]),
            .events([item(0, ["type": "message", "content": [["type": "output_text", "text": "Nothing here."]]]), Self.json(["type": "response.completed", "response": ["usage": ["input_tokens": 60, "output_tokens": 3]]])]),
            .events([Self.json(["type": "response.failed", "response": ["error": ["message": "it broke"]]])])
        ])
        // How much it takes is on the page of its family.
        let pages = try WebServer { path, _, send in
            let text = path == "/gpt-9.md" ? "# GPT-9\n\n- 400,000 context window\n- Maximum input tokens: 272,000\n- 12,345 max output tokens\n" : "none"
            send(WebServer.head(path == "/gpt-9.md" ? "200 OK" : "404 Not Found", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let computer = try start(), agent = "AGENTILOOP_RESPONSES=1 AGENTILOOP_MODEL_DOCS=http://10.0.51.1:\(pages.port) agent --json -a http://10.0.51.1:\(server.server.port)/v1 look"
        let shown = try outputInTime(of: agent, computer)
        let line = try XCTUnwrap(shown.components(separatedBy: "\n").first { $0.hasPrefix("{") }), result = try XCTUnwrap(JSONSerialization.jsonObject(with: Data(line.utf8)) as? JSON)
        XCTAssertEqual(result["result"] as? String, "Nothing here.")
        XCTAssertEqual((result["usage"] as? JSON)?["cache_read_tokens"] as? Int, 40)
        let request = server.requests[1], input = try XCTUnwrap(request["input"] as? [JSON])
        XCTAssertEqual(request["max_output_tokens"] as? Int, 12345)
        XCTAssertEqual(request["store"] as? Bool, false)
        XCTAssertTrue((request["instructions"] as? String)?.contains("AgentiLoop") == true)
        XCTAssertEqual((request["tools"] as? [JSON])?.first?["name"] as? String, "apply_patch")
        XCTAssertEqual(input.map { $0["type"] as? String }, ["message", "message", "function_call", "function_call_output"])
        XCTAssertEqual(((input[1]["content"] as? [JSON])?.first)?["type"] as? String, "output_text")
        XCTAssertEqual(input[2]["call_id"] as? String, "call_9")
        XCTAssertEqual(input[3]["output"] as? String, "(the folder is empty)")
        XCTAssertTrue(try outputInTime(of: agent, computer).contains("it broke"))
    }

    func testWhatItAsksAndWhatCountsAsAnAnswer() throws {
        let server = try ModelServer([
            Self.calls([("write_file", ["path": "a", "content": "x"])]), Self.says("Not that."),
            Self.calls([("write_file", ["path": "b", "content": "x"])]), Self.calls([("write_file", ["path": "c", "content": "x"])]), Self.says("Both."),
            Self.calls([("write_file", ["path": "d", "content": "x"])]), Self.says("As JSON.")
        ])
        let computer = try start(), agent = "agent -a http://10.0.51.1:\(server.server.port)/v1"
        computer.console.type(agent + "\n")
        try wait(for: "\n> ", computer)
        for (words, answer, end) in [("first", "abort", "Not that."), ("second", " Always ", "Both.")] {        // the other word that begins with a
            computer.console.type(words + "\n")
            try wait(for: "Allow?", computer)
            computer.console.type(answer + "\n")
            try wait(for: end, computer)
        }
        // Where nothing is going on, control-C is the end.
        computer.console.type("\u{3}")
        let after = try outputInTime(of: "echo out; echo *", computer)
        XCTAssertTrue(after.contains("out\nb c\n"), after)
        // It asks on the terminal while the answer goes to a file.
        computer.console.type("\(agent) --json make d > result\n")
        try wait(for: "Allow?", computer)
        computer.console.type("yes\n")
        try wait(until: { server.remaining == 0 }, computer)
        let kept = try outputInTime(of: "cat result d", computer)
        XCTAssertTrue(kept.contains(#"{"result":"As JSON.","is_error":false"#) && !kept.contains("Allow?"), kept)
        let empty = try outputInTime(of: "echo | \(agent) --json -; echo \"status $?\"", computer)
        XCTAssertTrue(empty.contains(#""is_error":true"#) && empty.contains(#""error":"`-` asks for"#) && empty.contains("status 1"), empty)
        XCTAssertTrue(try outputInTime(of: "agent --nonsense; echo", computer).contains("`--nonsense` is no option"))
        XCTAssertEqual(server.requests.count, 7)
    }

    func testAnswersAsServersGiveThem() throws {
        let computer = try start()
        // A quota that is used up is not tried again; a server that is overloaded within its answer is.
        let quota = try run(computer, [.status(429, #"{"error":{"type":"insufficient","message":"Usage limit reached"}}"#), Self.says("Never.")])
        XCTAssertTrue(quota.shown.contains("openai 429 (insufficient): Usage limit reached") && quota.shown.contains("status 1") && quota.server.remaining == 1, quota.shown)
        let busy = try run(computer, [.events([#"{"error":{"type":"overloaded_error","message":"wait"}}"#]), Self.says("Then.")])
        XCTAssertTrue(busy.shown.contains("[retry 1/3 in 1 s: overloaded_error: wait]") && busy.shown.contains("Then."), busy.shown)
        // The input is kept with its names in order, and numbers as they were written.
        let input = #"{"path":"n","content":"x","extra":{"b":1.50,"a":[{"d":1,"c":2}]}}"#
        let call = Self.chunk(["tool_calls": [["index": 0, "id": "c", "function": ["name": "write_file", "arguments": input]]]])
        let sorted = try run(computer, [.events([call, Self.chunk([:], finish: "stop"), "[DONE]"]), Self.says("Kept.")])
        let calls = try XCTUnwrap((sorted.server.requests[1]["messages"] as? [JSON])?[2]["tool_calls"] as? [JSON])
        XCTAssertEqual((calls[0]["function"] as? JSON)?["arguments"] as? String, #"{"content":"x","extra":{"a":[{"c":2,"d":1}],"b":1.50},"path":"n"}"#)
        XCTAssertTrue(sorted.shown.contains(#"[write_file {"content":"x","extra""#), sorted.shown)
        let tools = (sorted.server.requests[0]["tools"] as? [JSON] ?? []).compactMap { ($0["function"] as? JSON)?["name"] as? String }
        XCTAssertEqual(tools, tools.sorted())
        // What a sub-agent said before its last calls is its answer if nothing came after them.
        let silent = ModelServer.Reply.events([Self.chunk([:], finish: "stop"), "[DONE]"])
        let spoke = ModelServer.Reply.events([Self.chunk(["content": " It is 7. "]), Self.chunk(["tool_calls": [["index": 0, "id": "c", "function": ["name": "list_dir", "arguments": "{}"]]]]), Self.chunk([:], finish: "tool_calls"), "[DONE]"])
        let task = try run(computer, [Self.calls([("task", ["prompt": "Find it."]), ("task", ["prompt": " "])]), spoke, silent, Self.says("So 7.")])
        XCTAssertTrue(task.results[0].hasPrefix("It is 7.\n\n[sub-agent: 2 turn(s), 1 tool call(s)"), task.results[0])
        XCTAssertEqual(task.results[1], "invalid input: prompt is empty")
    }

    /// A model that Anthropic's list does not have by this name, from settings as people write them.
    func testAModelByAnotherName() throws {
        func event(_ value: JSON) -> String { Self.json(value) }
        let server = try ModelServer(models: #"{"data":[{"id":"claude-other","max_input_tokens":1000000,"max_tokens":9}]}"#, one: #"{"id":"claude-x","max_input_tokens":200000,"max_tokens":4321}"#, [
            .events([event(["type": "content_block_start", "index": 0, "content_block": ["type": "text", "text": ""]]), event(["type": "content_block_delta", "index": 0, "delta": ["type": "text_delta", "text": "Good."]]),
                     event(["type": "message_delta", "delta": ["stop_reason": "end_turn"], "usage": ["output_tokens": 3]])])
        ])
        let computer = try start()
        _ = try outputInTime(of: "mkdir $HOME/.agentiloop; echo ' export ANTHROPIC_API_KEY = \"sk-test\" ' > $HOME/.agentiloop/env; echo 'ANTHROPIC_BASE_URL= http://10.0.51.1:\(server.server.port)' >> $HOME/.agentiloop/env", computer)
        let shown = try outputInTime(of: "ANTHROPIC_API_KEY= AGENTILOOP_LOG=debug agent -m claude-x -p Anthropic hello", computer)
        XCTAssertTrue(shown.contains("Good.") && shown.contains("DEBUG turn") && shown.contains("stop_reason=end_turn"), shown)
        XCTAssertEqual(server.requests.first?["max_tokens"] as? Int, 4321)
    }

    /// What a tool wants to do is in a box that goes away; each thing that is told stands for itself; commands are not repeated.
    func testTheQuestionAndTheEntriesOnTheWholeScreen() throws {
        let long = (1...40).map { "line \($0)" }.joined(separator: "\n")
        let write = Self.calls([("write_file", ["path": "/Home/w/long", "content": long])])
        let server = try ModelServer([write, Self.says("Then not."), Self.says("Good.")])
        let computer = try start()
        _ = try outputInTime(of: "chmod 777 /Home/w", computer)
        func type(_ text: String) throws { try computer.typeOnKeyboard(text); for _ in 0..<80 { try step(computer) } }
        try move("Terminal", toX: 170, y: 60, computer)
        var window = try window("Terminal", computer)
        try drag((window.right - 6, window.bottom - 6), (window.x + 20 + 9 * 90, window.y + 32 + 20 + 18 * 34), computer)
        window = try self.window("Terminal", computer)
        let rows = (window.bottom - window.y - 32 - 20) / 18, columns = (window.right - window.x - 20) / 9
        func place(_ row: Int, _ column: Int) -> (Int, Int) { (window.x + 10 + 9 * column + 4, window.y + 32 + 10 + 18 * row + 9) }
        func shown() throws -> [String] {
            try drag(place(0, 1), place(rows - 5, columns - 3), computer)
            for _ in 0..<40 { try step(computer) }
            return try outputInTime(of: "cat /Home/.desktop/Clipboard; echo", computer).components(separatedBy: "\n")
        }
        try type("agent -a http://10.0.51.1:\(server.server.port)/v1\n")
        for _ in 0..<200 { try step(computer) }
        try type("go\n")
        try wait(until: { server.requests.count == 1 }, computer)
        for _ in 0..<100 { try step(computer) }
        let asked = try shown(), box = asked.joined(separator: "\n")
        XCTAssertTrue(box.contains("⚠ write_file wants to run") && box.contains("content: line 1 ") && box.contains(" line 12 ") && !box.contains("│     line 13"), box)
        XCTAssertTrue(box.contains("… 29 more lines"), box)
        let row = try XCTUnwrap(asked.firstIndex { $0.contains(" Yes ") && $0.contains(" Always ") }), line = asked[row]
        // What was copied begins with the cat's own line, and with column 1.
        try click(place(row - 1, line.distance(from: line.startIndex, to: try XCTUnwrap(line.range(of: " No ")).lowerBound) + 2), computer)
        try wait(until: { server.requests.count == 2 }, computer)
        for _ in 0..<100 { try step(computer) }
        try type("/plan\n")
        try type("/Home/w where")
        try click(place(rows - 3, 4 + 8), computer)     // one click puts the caret there
        try type("is \n")
        try wait(until: { server.requests.count == 3 }, computer)
        for _ in 0..<100 { try step(computer) }
        let text = try shown().joined(separator: "\n")
        XCTAssertFalse(text.contains("wants to run") || text.contains("line 12\n"), text)
        XCTAssertTrue(text.contains("> go\n\n  [write_file {\"content\":\"line 1"), text)
        XCTAssertTrue(text.contains("\n\n  ✖ permission denied: user declined `write_file`\n\nThen not.\n\n· plan mode is on"), text)
        XCTAssertTrue(text.contains("\n\n> /Home/w is where\n\nGood.") && !text.contains("> /plan"), text)
        XCTAssertEqual(toolResults(server.requests[1]), ["permission denied: user declined `write_file`"])
        try type("/quit\n")
    }

    /// X51 has no git; /diff reads the repository itself, and says what git would.
    func testWhatHasChangedInAGitRepository() throws {
        let manager = FileManager.default, folder = manager.temporaryDirectory.appendingPathComponent(UUID().uuidString)
        try manager.createDirectory(at: folder.appendingPathComponent("sub/deep"), withIntermediateDirectories: true)
        defer { try? manager.removeItem(at: folder) }
        func git(_ words: String...) throws -> String {
            let process = Process(), pipe = Pipe()
            process.executableURL = URL(fileURLWithPath: "/usr/bin/git")
            process.arguments = ["-C", folder.path, "-c", "user.name=a", "-c", "user.email=a@b", "-c", "core.abbrev=7", "-c", "status.renames=false", "-c", "diff.renames=false", "-c", "gc.auto=0"] + words
            process.environment = ["GIT_CONFIG_GLOBAL": "/dev/null", "GIT_CONFIG_NOSYSTEM": "1", "HOME": folder.path, "PATH": "/usr/bin:/bin"]
            process.standardOutput = pipe
            try process.run()
            let output = pipe.fileHandleForReading.readDataToEndOfFile()
            process.waitUntilExit()
            XCTAssertEqual(process.terminationStatus, 0, "git \(words)")
            return String(decoding: output, as: UTF8.self)
        }
        func write(_ name: String, _ text: String) throws { try Data(text.utf8).write(to: folder.appendingPathComponent(name)) }
        let lines = (1...60).map { "line \($0)" }
        _ = try git("init", "-q", "--template=")
        try write("many.c", (["int start(void) {"] + lines).joined(separator: "\n") + "\n")
        try write("sub/gone", "it was here\n")
        try write("sub/deep/kept", "as it was\n")
        try write(".gitignore", "*.log\n")
        _ = try git("add", "-A"); _ = try git("commit", "-q", "-m", "first")
        try write("many.c", (["int start(void) {"] + lines + ["the end"]).joined(separator: "\n") + "\n")
        _ = try git("commit", "-q", "-a", "-m", "second")
        _ = try git("gc", "-q")                     // now all is in a pack, some of it as differences
        try write("loose", "one\ntwo")
        _ = try git("add", "loose"); _ = try git("commit", "-q", "-m", "third")
        var changed = lines
        changed[29] = "another"; changed.remove(at: 50)
        try write("many.c", (["int start(void) {"] + changed + ["the end"]).joined(separator: "\n") + "\n")
        try write("loose", "one\ntwo\nthree")
        try write("staged", "new\n"); _ = try git("add", "staged")
        try manager.removeItem(at: folder.appendingPathComponent("sub/gone"))
        try manager.createDirectory(at: folder.appendingPathComponent("other"), withIntermediateDirectories: true)
        for name in ["other/x", "x.log", "sub/new file"] { try write(name, "y\n") }

        // All of it goes over to X51.
        let names = try XCTUnwrap(manager.subpaths(atPath: folder.path)).sorted(), web = try WebServer { path, _, send in
            let bytes = Int(path.dropFirst()).flatMap { try? Data(contentsOf: folder.appendingPathComponent(names[$0])) } ?? Data()
            send(WebServer.head("200 OK", "Content-Length: \(bytes.count)") + bytes)
        }
        let computer = try start()
        for (number, name) in names.enumerated() {
            var isFolder: ObjCBool = false
            _ = manager.fileExists(atPath: folder.appendingPathComponent(name).path, isDirectory: &isFolder)
            _ = try outputInTime(of: isFolder.boolValue ? "mkdir '\(name)'" : "fetch -o '\(name)' http://10.0.51.1:\(web.port)/\(number)", computer)
        }
        let server = try ModelServer([]), agent = "agent --new -a http://10.0.51.1:\(server.server.port)/v1\n"
        func shown(_ command: String) throws -> String {
            let start = computer.console.transcript.count
            computer.console.type(command)
            try wait(for: "\n> ", computer)
            computer.console.type("/diff\n")
            try wait(for: "\n> ", computer)
            computer.console.type("/quit\n")
            _ = try outputInTime(of: "cd /Home/w", computer)
            return String(decoding: computer.console.transcript[start...], as: UTF8.self)
        }
        let status = try git("status", "--short"), wanted = status + "\n" + (try git("diff", "HEAD", "--no-color"))
        XCTAssertTrue(status.contains(" M many.c\n") && status.contains("A  staged\n") && status.contains("?? other/\n") && wanted.contains("@@ -28,7 +28,7 @@ line 26"), wanted)
        let all = try shown(agent)
        XCTAssertTrue(all.contains(wanted), "\(all)\n--- is not\n\(wanted)")
        // From a folder in it the paths are other ones.
        let below = try shown("cd sub; " + agent)
        XCTAssertTrue(below.contains(" D gone\n") && below.contains(" M ../many.c\n") && below.contains("?? \"new file\"\n"), below)
        _ = try outputInTime(of: "mkdir /Home/plain", computer)
        XCTAssertTrue(try shown("cd /Home/plain; " + agent).contains("no git repository here"))
    }

    /// The first time, in a window: the questions are asked on the whole screen, and the key is not to be seen.
    func testItsSetupOnTheWholeScreen() throws {
        let server = try ModelServer([Self.says("Hello.")])
        let computer = try start()
        func type(_ text: String) throws { try computer.typeOnKeyboard(text); for _ in 0..<80 { try step(computer) } }
        try move("Terminal", toX: 170, y: 60, computer)
        let window = try window("Terminal", computer)
        try type("agent\n")
        for _ in 0..<100 { try step(computer) }
        try type("1\n")
        try type("http://10.0.51.1:\(server.server.port)/v1\n")
        try type("hidden")
        func shown() throws -> String {
            try drag((window.x + 10 + 9 + 4, window.y + 32 + 10 + 9), (window.right - 40, window.bottom - 20 - 18), computer)
            for _ in 0..<40 { try step(computer) }
            return try outputInTime(of: "cat /Home/.desktop/Clipboard; echo", computer)
        }
        let before = try shown()
        XCTAssertTrue(before.contains("Key, if it wants one") && !before.contains("hidden"), before)
        try type("\n")
        for _ in 0..<150 { try step(computer) }
        try type("\n")              // the model it proposes
        for _ in 0..<150 { try step(computer) }
        let after = try shown()
        XCTAssertTrue(after.contains("All set: openai / small") && !after.contains("hidden"), after)
        try type("hello\n")
        try wait(until: { server.requests.count == 1 }, computer)
        for _ in 0..<80 { try step(computer) }
        try type("/quit\n")
        let kept = try outputInTime(of: "cat /Home/.agentiloop/env /Home/.agentiloop/settings.json /Home/.agentiloop/history.txt", computer)
        XCTAssertTrue(kept.contains("OPENAI_API_KEY=hidden") && kept.contains(#""tui":true"#) && kept.contains("\nhello"), kept)
        XCTAssertEqual(kept.components(separatedBy: "hidden").count, 2, "the key is kept somewhere else too: \(kept)")
    }

    /// All of them start at once; a slow one is waited for only once.
    func testServersStartTogether() throws {
        let web = try WebServer { path, body, send in
            let asked = (try? JSONSerialization.jsonObject(with: body)) as? JSON ?? [:], method = asked["method"] as? String ?? ""
            let results: [String: JSON] = ["initialize": ["capabilities": ["tools": [:] as JSON, "prompts": [:] as JSON]], "tools/list": ["tools": [["name": "far"]]], "prompts/list": ["prompts": [["name": "ask"]]],
                                           "prompts/get": ["messages": [["role": "user", "content": ["type": "text", "text": "From afar."]]]]]
            guard let identifier = asked["id"], let result = results[method] else { send(WebServer.head("202 Accepted", "Content-Length: 0")); return }
            if method == "initialize" { usleep(300_000) }
            let text = Self.json(["jsonrpc": "2.0", "id": identifier, "result": result])
            send(WebServer.head("200 OK", "Content-Type: application/json", "Mcp-Session-Id: s7", "Content-Length: \(text.utf8.count)") + Data(text.utf8))
        }
        let script = "echo begun >> log; sleep 1; echo ready >> log; read line; echo '{\"jsonrpc\":\"2.0\",\"id\":1,\"result\":{\"capabilities\":{\"tools\":{}}}}'; read line; read line; echo '{\"jsonrpc\":\"2.0\",\"id\":2,\"result\":{\"tools\":[{\"name\":\"near\"}]}}'; read line"
        let settings = Self.json(["mcpServers": ["a": ["command": "sh", "args": ["slow.sh"]] as JSON, "b": ["command": "sh", "args": ["slow.sh"]] as JSON, "c": ["url": "http://10.0.51.1:\(web.port)/mcp"], "d": ["url": "http://10.0.51.1:1/mcp"], "e": ["command": "no-such-program"]]])
        let computer = try start()
        _ = try run(computer, [Self.calls([("write_file", ["path": "slow.sh", "content": script]), ("write_file", ["path": ".mcp.json", "content": settings])]), Self.says("Ready.")])
        let server = try ModelServer([Self.says("Used.")])
        computer.console.type("agent --new --yes -a http://10.0.51.1:\(server.server.port)/v1\n")
        try wait(for: "\n> ", computer)
        XCTAssertTrue(computer.console.transcriptText.contains("mcp: 3 server(s) connected, 3 tool(s)"))
        XCTAssertTrue(computer.console.transcriptText.contains("failed to launch `no-such-program`"))
        computer.console.type("/mcp__c__ask\n")
        try wait(for: "Used.", computer)
        computer.console.type("/quit\n")
        XCTAssertEqual((server.requests.first?["messages"] as? [JSON])?.last?["content"] as? String, "From afar.")
        XCTAssertTrue(try outputInTime(of: "cat log", computer).contains("begun\nbegun\nready\nready"))
    }
}

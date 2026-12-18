"""Console prompts and manual event markers for the handoff walk capture."""

from unicodedata import east_asian_width


WALK_CAPTURE_SECONDS = 260
WALK_START_TIMES = tuple(range(20, 231, 30))
WALK_DURATION = 10


class WalkGuide:
    def __init__(self, keyboard):
        self.keyboard = keyboard
        self.events = []
        self.walking = False
        self.last_space_time = float("-inf")
        self.last_display = None
        self.display_width = 0

    def start(self):
        # Discard input typed while waiting for CSI or during the countdown.
        while self.keyboard.kbhit():
            self.keyboard.getwch()

    def update(self, elapsed):
        while self.keyboard.kbhit():
            key = self.keyboard.getwch()
            if key in ("\x00", "\xe0"):
                self.keyboard.getwch()  # Windows extended key scan code.
                continue
            if key == " ":
                # Holding the key produces repeated spaces on a Windows console.
                if elapsed - self.last_space_time >= 1.1:
                    self.walking = not self.walking
                    self.events.append({
                        "event": "walk_start" if self.walking else "walk_stop",
                        "elapsed_seconds": round(elapsed, 3),
                    })
                self.last_space_time = elapsed

        shown_second = int(elapsed)
        display = (shown_second, self.walking, len(self.events))
        if display == self.last_display:
            return
        self.last_display = display

        prompt = "走動已排完，請留在區外"
        for index, start in enumerate(WALK_START_TIMES, start=1):
            if shown_second < start:
                prompt = f"留在區外｜{start - shown_second:2d} 秒後第 {index} 次走動"
                break
            if shown_second < start + WALK_DURATION:
                prompt = f"第 {index} 次走動｜預定剩 {start + WALK_DURATION - shown_second:2d} 秒"
                break

        action = "空白鍵：標記停止" if self.walking else "空白鍵：標記開始"
        line = (f"{shown_second:03d}/{WALK_CAPTURE_SECONDS} 秒｜{prompt}｜"
                f"已標 {len(self.events):02d} 筆｜{action}")
        columns = sum(2 if east_asian_width(char) in ("F", "W") else 1 for char in line)
        padding = " " * max(self.display_width - columns, 0)
        print(f"\r{line}{padding}", end="", flush=True)
        self.display_width = columns

    def finish(self):
        print()
        complete_walks = len(self.events) // 2
        print(f"走動標記：{complete_walks}/{len(WALK_START_TIMES)} 次有完整起訖。")
        if self.walking:
            print("最後一次走動缺少停止標記，JSON 保留原始按鍵紀錄。")
        return {
            "timebase": "seconds_since_capture_start",
            "planned_start_seconds": list(WALK_START_TIMES),
            "planned_walk_seconds": WALK_DURATION,
            "events": self.events,
            "complete_walks": complete_walks,
            "unclosed_walk": self.walking,
        }

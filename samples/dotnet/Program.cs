using System.Diagnostics;
using System.Collections.Concurrent;
using System.ComponentModel;
using System.Drawing.Drawing2D;

namespace IoTPowerSample;

internal static class Program
{
    [STAThread]
    private static void Main(string[] args)
    {
        if (args.Contains("--device-self-test"))
        {
            using var device = new DirectDevice();
            string id = device.ListDevices().First();
            device.Open(id);
            int frames = 0;
            var timer = Stopwatch.StartNew();
            while (timer.Elapsed < TimeSpan.FromSeconds(8) && frames < 5)
            {
                byte kind = device.ParseNext();
                if (kind == 4) device.Send(8);
                if (kind != 1) continue;
                frames++;
                double voltage = Enumerable.Range(0, 800).Average(i => device.Sample(i).Voltage);
                Console.WriteLine($"{device.PacketId()} {voltage:F4} V");
            }
            if (frames == 0) Environment.ExitCode = 2;
            return;
        }
        ApplicationConfiguration.Initialize();
        try { Application.Run(new MainForm()); }
        catch (Exception ex) { MessageBox.Show(ex.Message, "IoT Power CC", MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }
}

internal readonly record struct Bucket(double Seconds, double Voltage, double VoltageMin,
    double VoltageMax, double Current, double CurrentMin, double CurrentMax, double Power);

internal readonly record struct Snapshot(Bucket[] History, double Voltage, double Current,
    double Power, long Packets, long Missing, long Duplicate, long Reverse, string Status, PpsInfo Pps);

internal sealed class Sampler : IDisposable
{
    private readonly DirectDevice device;
    private readonly object gate = new();
    private readonly Queue<Bucket> history = new();
    private readonly ConcurrentQueue<(string Kind, ushort Voltage, ushort Current, bool On)> commands = new();
    private CancellationTokenSource? cancellation;
    private Task? worker;
    private double voltage, current, power;
    private long packets, missing, duplicate, reverse;
    private string status = "等待连接";
    private long sampleOffset;
    private PpsInfo pps;

    public Sampler(DirectDevice device) => this.device = device;
    public bool IsRunning => worker is { IsCompleted: false };

    public void Start(string deviceId)
    {
        if (IsRunning) return;
        cancellation?.Dispose();
        cancellation = new CancellationTokenSource();
        lock (gate)
        {
            history.Clear();
            voltage = current = power = 0;
            packets = missing = duplicate = reverse = sampleOffset = 0;
            pps = default;
            status = "正在连接 " + deviceId;
        }
        worker = Task.Run(() => Capture(deviceId, cancellation.Token));
    }

    public void Stop() => cancellation?.Cancel();

    public string[] ListDevices() => device.ListDevices();

    public void QueryPps() => commands.Enqueue(("query", 0, 0, false));
    public void SetPd(bool on) => commands.Enqueue(("pd", 0, 0, on));
    public void SetPps(ushort voltage, ushort current) => commands.Enqueue(("pps", voltage, current, true));

    public Snapshot Read()
    {
        lock (gate)
            return new(history.ToArray(), voltage, current, power,
                packets, missing, duplicate, reverse, status, pps);
    }

    private void Capture(string deviceId, CancellationToken token)
    {
        uint? previousId = null;
        try
        {
            device.Open(deviceId);
            lock (gate) status = "正在采集 " + deviceId;
            bool ppsQueried = false;
            bool pendingSetReply = false;
            int retries = 0;
            DateTime openedAt = DateTime.UtcNow, lastQuery = openedAt;
            while (!token.IsCancellationRequested)
            {
                while (commands.TryDequeue(out var request))
                {
                    if (request.Kind == "query") device.Send(8);
                    else if (request.Kind == "pd") { device.Send(6, 3300, 2000, request.On); pendingSetReply = true; }
                    else if (request.Kind == "pps") { device.Send(6, request.Voltage, request.Current); pendingSetReply = true; }
                    lock (gate) status = "已发送设备命令，等待回复";
                }
                byte result = device.ParseNext();
                if (result == 4 && !ppsQueried) { device.Send(8); ppsQueried = true; }
                if (result == 8) { lock (gate) pps = device.Pps; }
                if (result == 6)
                {
                    lock (gate) status = "设备已回复设置命令，请核对 CC 屏幕与实测电压";
                    if (pendingSetReply) { device.Send(8); pendingSetReply = false; }
                }
                if (packets == 0 && DateTime.UtcNow - lastQuery > TimeSpan.FromSeconds(3))
                { device.Send(4); lastQuery = DateTime.UtcNow; }
                if (packets == 0 && DateTime.UtcNow - openedAt > TimeSpan.FromSeconds(9))
                {
                    if (retries >= 2) throw new InvalidOperationException("USB 已连接，但重连两次后仍无采样");
                    retries++; lock (gate) status = $"无采样，自动重连第 {retries} 次";
                    device.Close(); device.Open(deviceId); ppsQueried = false;
                    openedAt = lastQuery = DateTime.UtcNow; continue;
                }
                if (result == 0) { Thread.Sleep(2); continue; }
                if (result != 1) { Thread.Sleep(2); continue; }
                uint id = device.PacketId();
                long gap = 0;
                bool isDuplicate = false, isReverse = false;
                if (previousId.HasValue)
                {
                    uint delta = unchecked(id - previousId.Value);
                    if (delta == 0) isDuplicate = true;
                    else if (delta < 0x80000000u) gap = delta - 1;
                    else isReverse = true;
                }
                previousId = id;
                // The same 800-point / 100-point-bucket algorithm as the Python sample.
                Bucket[] buckets = new Bucket[8];
                double voltageSum = 0, currentSum = 0, powerSum = 0;
                long offset = sampleOffset + Math.Min(gap, 1000) * 800;
                for (int b = 0; b < 8; b++)
                {
                    double vSum = 0, iSum = 0, pSum = 0;
                    double vMin = double.PositiveInfinity, iMin = double.PositiveInfinity;
                    double vMax = double.NegativeInfinity, iMax = double.NegativeInfinity;
                    for (int n = 0; n < 100; n++)
                    {
                        var (v, i) = device.Sample(b * 100 + n);
                        if (!double.IsFinite(v) || !double.IsFinite(i))
                            throw new InvalidOperationException($"第 {id} 包含非有限采样值");
                        vSum += v; iSum += i; pSum += v * i; powerSum += v * i;
                        vMin = Math.Min(vMin, v); vMax = Math.Max(vMax, v);
                        iMin = Math.Min(iMin, i); iMax = Math.Max(iMax, i);
                    }
                    buckets[b] = new((offset + b * 100 + 50) / 10000.0,
                        vSum / 100, vMin, vMax, iSum / 100, iMin, iMax, pSum / 100);
                    voltageSum += vSum; currentSum += iSum;
                }
                sampleOffset = offset + 800;
                lock (gate)
                {
                    foreach (Bucket bucket in buckets) history.Enqueue(bucket);
                    while (history.Count > 6100) history.Dequeue();
                    voltage = voltageSum / 800;
                    current = currentSum / 800;
                    power = powerSum / 800;
                    packets++; missing += gap;
                    if (isDuplicate) duplicate++;
                    if (isReverse) reverse++;
                }
            }
        }
        catch (Exception ex) { lock (gate) status = "错误：" + ex.Message; }
        finally
        {
            try { device.Close(); }
            catch (Exception ex) { lock (gate) status = "关闭失败：" + ex.Message; }
            lock (gate) if (!status.StartsWith("错误：") && !status.StartsWith("关闭失败：")) status = "已断开";
        }
    }

    public void Dispose()
    {
        Stop();
        worker?.Wait(TimeSpan.FromSeconds(3));
        cancellation?.Dispose();
        device.Dispose();
    }
}

internal sealed class UnitScale
{
    private readonly string[] labels;
    private readonly double[] factors = [1e-9, 1e-6, 1e-3, 1, 1e3, 1e6];
    private int index;

    public UnitScale(string symbol, int initialIndex = 3)
    {
        index = initialIndex;
        labels = ["n" + symbol, "µ" + symbol, "m" + symbol,
            symbol, "k" + symbol, "M" + symbol];
    }

    public void Update(double value)
    {
        double magnitude = Math.Abs(value);
        if (magnitude == 0) return;
        while (index < factors.Length - 1 && magnitude / factors[index] > 1200) index++;
        while (index > 0 && magnitude / factors[index] < 0.98) index--;
    }

    public double Convert(double value) => value / factors[index];
    public string Label => labels[index];
    public string Format(double value) => $"{Convert(value):0.####} {Label}";
}

internal sealed class MainForm : Form
{
    private readonly Sampler sampler;
    private readonly System.Windows.Forms.Timer timer = new() { Interval = 100 };
    private readonly ComboBox devices = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 190 };
    private readonly ComboBox average = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 200 };
    private readonly ComboBox axisMode = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 200 };
    private readonly TrackBar window = new() { Minimum = 10, Maximum = 60, Value = 10, TickFrequency = 10, Width = 550 };
    private readonly TrackBar speed = new() { Minimum = 1, Maximum = 20, Value = 10, TickFrequency = 5, Width = 550 };
    private readonly Button connect = new() { Text = "连接", Width = 90 };
    private readonly Button refresh = new() { Text = "刷新", Width = 70 };
    private readonly Button stop = new() { Text = "断开", Width = 70, Enabled = false };
    private readonly Label voltage = NewValueLabel();
    private readonly Label current = NewValueLabel();
    private readonly Label power = NewValueLabel();
    private readonly Label status = new() { AutoSize = false, Width = 210, Height = 44 };
    private readonly Label counters = new() { AutoSize = false, Width = 210, Height = 50 };
    private readonly Label pdStatus = new() { Width = 210, Height = 25, Text = "PD 状态未知" };
    private readonly Label ppsRange = new() { Width = 210, Height = 44, Text = "尚未查询 PPS 范围" };
    private readonly Button pdOn = new() { Text = "开启 PD", Width = 95 };
    private readonly Button pdOff = new() { Text = "关闭 PD", Width = 95 };
    private readonly Button queryPps = new() { Text = "查询 PPS", Width = 95 };
    private readonly Button applyPps = new() { Text = "应用 PPS", Width = 95 };
    private readonly TextBox ppsVoltage = new() { Text = "5000", Width = 94 };
    private readonly TextBox ppsCurrent = new() { Text = "200", Width = 94 };
    private readonly TextBox iMin = new() { Text = "0", Width = 94 }, iMax = new() { Text = "2", Width = 94 };
    private readonly TextBox vMin = new() { Text = "0", Width = 94 }, vMax = new() { Text = "6", Width = 94 };
    private readonly Plot plot = new() { Dock = DockStyle.Fill };
    private readonly UnitScale voltageUnit = new("V"), currentUnit = new("A", 2), powerUnit = new("W");
    private bool closing;
    private long lastDrawPackets = -1;

    private static Label NewValueLabel() => new()
    {
        Dock = DockStyle.Top, Height = 43, Font = new Font("Segoe UI", 20, FontStyle.Bold),
        ForeColor = Color.FromArgb(25, 50, 80), Text = "—"
    };

    public MainForm()
    {
        Text = "IoT Power CC · .NET 样例";
        MinimumSize = new Size(850, 560);
        Size = new Size(1180, 730);
        BackColor = Color.White;
        Font = new Font("Microsoft YaHei UI", 9);
        sampler = new(new DirectDevice());

        var sidebar = new Panel { Dock = DockStyle.Left, Width = 245, BackColor = Color.FromArgb(242, 243, 245), Padding = new Padding(14) };
        Controls.Add(plot);
        Controls.Add(sidebar);
        var bottom = new TableLayoutPanel { Dock = DockStyle.Bottom, Height = 95,
            ColumnCount = 2, RowCount = 2, BackColor = Color.FromArgb(242, 243, 245) };
        bottom.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 140));
        bottom.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100));
        Controls.Add(bottom);
        bottom.Controls.Add(new Label { Text = "时间窗口 10–60 秒", Width = 130, Height = 28 }, 0, 0);
        bottom.Controls.Add(window, 1, 0);
        bottom.Controls.Add(new Label { Text = "刷新 1–20 帧/秒", Width = 130, Height = 28 }, 0, 1);
        bottom.Controls.Add(speed, 1, 1);
        sidebar.BringToFront();

        var left = new FlowLayoutPanel { Dock = DockStyle.Fill, FlowDirection = FlowDirection.TopDown,
            WrapContents = false, AutoScroll = true, BackColor = sidebar.BackColor };
        sidebar.Controls.Add(left);
        AddReading(left, "电压（包均值）", voltage, Color.FromArgb(0, 105, 170));
        AddReading(left, "电流（包均值）", current, Color.FromArgb(0, 140, 95));
        AddReading(left, "功率（包均值，估算）", power, Color.FromArgb(175, 100, 0));
        left.Controls.Add(new Label { Text = "功率不进入曲线图", Width = 210, Height = 33 });
        left.Controls.Add(new Label { Text = "设备", Width = 210, Height = 22 });
        left.Controls.Add(devices);
        left.Controls.Add(refresh);
        left.Controls.Add(connect);
        left.Controls.Add(stop);
        left.Controls.Add(new Label { Text = "当前显示", Width = 210, Height = 24 });
        average.Items.AddRange(["瞬时值", "秒平均", "分平均", "5秒平均", "10秒平均", "30秒平均"]);
        average.SelectedIndex = 0;
        left.Controls.Add(average);
        left.Controls.Add(new Label { Text = "纵轴", Width = 210, Height = 24 });
        axisMode.Items.AddRange(["自适应", "按最大值", "对数坐标", "手动范围"]);
        axisMode.SelectedIndex = 0;
        left.Controls.Add(axisMode);
        left.Controls.Add(new Label { Text = "I 最小/最大 A", Width = 210, Height = 23 });
        left.Controls.Add(iMin); left.Controls.Add(iMax);
        left.Controls.Add(new Label { Text = "V 最小/最大 V", Width = 210, Height = 23 });
        left.Controls.Add(vMin); left.Controls.Add(vMax);
        left.Controls.Add(status);
        left.Controls.Add(counters);
        left.Controls.Add(new Label { Text = "PD 开关", Width = 210, Height = 24, Font = new Font(Font, FontStyle.Bold) });
        left.Controls.Add(pdStatus);
        left.Controls.Add(pdOn); left.Controls.Add(pdOff);
        left.Controls.Add(new Label { Text = "PPS 调节", Width = 210, Height = 24, Font = new Font(Font, FontStyle.Bold) });
        left.Controls.Add(queryPps); left.Controls.Add(ppsRange);
        left.Controls.Add(new Label { Text = "电压 mV / 电流 mA", Width = 210, Height = 23 });
        left.Controls.Add(ppsVoltage); left.Controls.Add(ppsCurrent); left.Controls.Add(applyPps);
        left.Controls.Add(new Label { Width = 210, Height = 80,
            Text = "直接 WinUSB，无原厂 DLL。PD 切换前请确认输出空载；功率逐点按 V × A 计算。" });

        refresh.Click += (_, _) => RefreshDevices();
        connect.Click += (_, _) =>
        {
            if (devices.SelectedItem is not string id) return;
            sampler.Start(id);
            lastDrawPackets = -1;
            connect.Enabled = refresh.Enabled = devices.Enabled = false;
            stop.Enabled = true;
        };
        stop.Click += (_, _) => { sampler.Stop(); stop.Enabled = false; };
        window.ValueChanged += (_, _) => { plot.WindowSeconds = window.Value; plot.Invalidate(); };
        speed.ValueChanged += (_, _) => timer.Interval = 1000 / speed.Value;
        axisMode.SelectedIndexChanged += (_, _) => { plot.AxisMode = axisMode.SelectedIndex; plot.Invalidate(); };
        foreach (TextBox box in new[] { iMin, iMax, vMin, vMax })
            box.TextChanged += (_, _) => { UpdateManualRange(); plot.Invalidate(); };
        queryPps.Click += (_, _) => { if (sampler.IsRunning) sampler.QueryPps(); };
        pdOn.Click += (_, _) => SetPd(true);
        pdOff.Click += (_, _) => SetPd(false);
        applyPps.Click += (_, _) => SetPps();
        timer.Tick += (_, _) => RefreshUi();
        timer.Start();
        RefreshDevices();
    }

    private static void AddReading(FlowLayoutPanel parent, string title, Label value, Color color)
    {
        parent.Controls.Add(new Label { Text = title, Width = 210, Height = 25,
            Font = new Font("Microsoft YaHei UI", 10, FontStyle.Bold) });
        value.Width = 210; value.ForeColor = color;
        parent.Controls.Add(value);
        parent.Controls.Add(new Panel { Width = 210, Height = 1, BackColor = Color.LightGray,
            Margin = new Padding(0, 0, 0, 18) });
    }

    private void RefreshDevices()
    {
        try
        {
            devices.Items.Clear();
            devices.Items.AddRange(samplerDevices());
            if (devices.Items.Count > 0) devices.SelectedIndex = 0;
            status.Text = devices.Items.Count == 0 ? "未找到设备" : "等待连接";
        }
        catch (Exception ex) { status.Text = "枚举失败：" + ex.Message; }
    }

    // The same Device instance is owned by Sampler. Enumeration is only called when idle.
    private string[] samplerDevices() => sampler.ListDevices();

    private void SetPd(bool on)
    {
        Snapshot state = sampler.Read();
        if (!sampler.IsRunning || state.Packets == 0 || !state.Pps.Known) return;
        string action = on ? "开启" : "关闭";
        if (MessageBox.Show($"{action} PD 前请确认 CC 输出端空载。继续？", "确认输出空载",
                MessageBoxButtons.YesNo, MessageBoxIcon.Warning) == DialogResult.Yes)
            sampler.SetPd(on);
    }

    private void SetPps()
    {
        Snapshot state = sampler.Read();
        PpsInfo p = state.Pps;
        if (!sampler.IsRunning || state.Packets == 0 || !p.Known || !p.On || !p.Supported) return;
        if (!ushort.TryParse(ppsVoltage.Text, out ushort mv) || !ushort.TryParse(ppsCurrent.Text, out ushort ma) ||
            mv < p.MinVoltageMv || mv > p.MaxVoltageMv || ma < p.MinCurrentMa || ma > p.MaxCurrentMa)
        { status.Text = "PPS 设定超出设备范围或不是整数"; return; }
        if (MessageBox.Show($"请确认 CC 处于 PPS 页面，输出设备可承受 {mv} mV / {ma} mA。继续？", "确认 PPS 设置",
                MessageBoxButtons.YesNo, MessageBoxIcon.Warning) == DialogResult.Yes)
            sampler.SetPps(mv, ma);
    }

    private void UpdateManualRange()
    {
        if (double.TryParse(iMin.Text, out double il) && double.TryParse(iMax.Text, out double ih) &&
            double.TryParse(vMin.Text, out double vl) && double.TryParse(vMax.Text, out double vh) &&
            double.IsFinite(il) && double.IsFinite(ih) && double.IsFinite(vl) && double.IsFinite(vh) && il < ih && vl < vh)
            plot.SetManualRange(vl, vh, il, ih);
    }

    private void RefreshUi()
    {
        if (closing) { if (!sampler.IsRunning) Close(); return; }
        Snapshot data = sampler.Read();
        if (data.Packets > 0)
        {
            double v = data.Voltage, i = data.Current, p = data.Power;
            int seconds = average.SelectedIndex switch { 1 => 1, 2 => 60, 3 => 5, 4 => 10, 5 => 30, _ => 0 };
            if (seconds > 0 && data.History.Length > 0)
            {
                double end = data.History[^1].Seconds;
                Bucket[] rows = data.History.Where(x => x.Seconds >= end - seconds).ToArray();
                if (rows.Length > 0) { v = rows.Average(x => x.Voltage); i = rows.Average(x => x.Current); p = rows.Average(x => x.Power); }
            }
            voltageUnit.Update(v); currentUnit.Update(i); powerUnit.Update(p);
            voltage.Text = voltageUnit.Format(v);
            current.Text = currentUnit.Format(i);
            power.Text = powerUnit.Format(p);
            if (lastDrawPackets != data.Packets)
            {
                plot.SetData(data.History, voltageUnit, currentUnit);
                lastDrawPackets = data.Packets;
            }
        }
        status.Text = data.Status;
        counters.Text = $"包 {data.Packets}  ·  缺号 {data.Missing}\n重复 {data.Duplicate}  ·  倒序 {data.Reverse}";
        PpsInfo ps = data.Pps;
        pdStatus.Text = !ps.Known ? "PD 状态未知" : ps.On ? "PD 已开启" : "PD 已关闭";
        ppsRange.Text = !ps.Known ? "尚未查询 PPS 范围" : ps.Supported ?
            $"PPS {ps.MinVoltageMv}–{ps.MaxVoltageMv} mV / {ps.MinCurrentMa}–{ps.MaxCurrentMa} mA" : "未报告 PPS 支持";
        pdOn.Enabled = sampler.IsRunning && data.Packets > 0 && ps.Known && !ps.On;
        pdOff.Enabled = sampler.IsRunning && data.Packets > 0 && ps.Known && ps.On;
        queryPps.Enabled = sampler.IsRunning && data.Packets > 0;
        applyPps.Enabled = sampler.IsRunning && data.Packets > 0 && ps.Known && ps.On && ps.Supported;
        if (!sampler.IsRunning && !connect.Enabled)
        {
            connect.Enabled = refresh.Enabled = devices.Enabled = true;
            stop.Enabled = false;
        }
    }

    protected override void OnFormClosing(FormClosingEventArgs e)
    {
        if (sampler.IsRunning)
        {
            e.Cancel = true;
            closing = true;
            sampler.Stop();
            status.Text = "正在关闭采样…";
            return;
        }
        timer.Stop();
        sampler.Dispose();
        base.OnFormClosing(e);
    }
}

internal sealed class Plot : Control
{
    private Bucket[] data = [];
    private UnitScale? voltageUnit, currentUnit;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int WindowSeconds { get; set; } = 10;
    [DesignerSerializationVisibility(DesignerSerializationVisibility.Hidden)]
    public int AxisMode { get; set; }
    private double manualVMin = 0, manualVMax = 6, manualIMin = 0, manualIMax = 2;
    public void SetManualRange(double vl, double vh, double il, double ih)
    { manualVMin = vl; manualVMax = vh; manualIMin = il; manualIMax = ih; }

    public Plot()
    {
        DoubleBuffered = true;
        ResizeRedraw = true;
        BackColor = Color.White;
    }

    public void SetData(Bucket[] history, UnitScale voltage, UnitScale current)
    {
        data = history;
        voltageUnit = voltage;
        currentUnit = current;
        if (Visible) Invalidate();
    }

    protected override void OnPaint(PaintEventArgs e)
    {
        base.OnPaint(e);
        e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
        e.Graphics.Clear(Color.White);
        var bounds = new Rectangle(72, 48, Math.Max(1, Width - 145), Math.Max(1, Height - 100));
        if (bounds.Width < 100 || bounds.Height < 100) return;
        using var grid = new Pen(Color.FromArgb(225, 228, 232));
        using var axis = new Pen(Color.FromArgb(90, 110, 125));
        using var vPen = new Pen(Color.FromArgb(0, 105, 170), 1.7f);
        using var iPen = new Pen(Color.FromArgb(0, 140, 95), 1.7f);
        using var labelBrush = new SolidBrush(Color.FromArgb(45, 60, 70));
        using var smallFont = new Font("Segoe UI", 9);
        using var titleFont = new Font("Microsoft YaHei UI", 12, FontStyle.Bold);
        e.Graphics.DrawString("电压 / 电流实时曲线", titleFont, labelBrush, bounds.Left, 10);
        if (data.Length == 0)
        {
            e.Graphics.DrawString("等待采样数据", titleFont, labelBrush, bounds.Left + 25, bounds.Top + 25);
            return;
        }
        double end = data[^1].Seconds;
        double start = Math.Max(0, end - WindowSeconds);
        int first = Array.FindIndex(data, b => b.Seconds >= start);
        if (first < 0) first = 0;
        double vMin = double.PositiveInfinity, vMax = double.NegativeInfinity;
        double iMin = double.PositiveInfinity, iMax = double.NegativeInfinity;
        for (int n = AxisMode == 1 ? 0 : first; n < data.Length; n++)
        {
            if (AxisMode != 2 || data[n].VoltageMin > 0) vMin = Math.Min(vMin, data[n].VoltageMin);
            if (AxisMode != 2 || data[n].VoltageMax > 0) vMax = Math.Max(vMax, data[n].VoltageMax);
            if (AxisMode != 2 || data[n].CurrentMin > 0) iMin = Math.Min(iMin, data[n].CurrentMin);
            if (AxisMode != 2 || data[n].CurrentMax > 0) iMax = Math.Max(iMax, data[n].CurrentMax);
        }
        if (AxisMode == 3) { vMin = manualVMin; vMax = manualVMax; iMin = manualIMin; iMax = manualIMax; }
        else if (AxisMode == 2)
        {
            if (!double.IsFinite(vMin) || !double.IsFinite(vMax) || vMin >= vMax) { vMin = .001; vMax = 1; }
            if (!double.IsFinite(iMin) || !double.IsFinite(iMax) || iMin >= iMax) { iMin = .000001; iMax = 1; }
        }
        else { Expand(ref vMin, ref vMax); Expand(ref iMin, ref iMax); }
        for (int t = 0; t <= 5; t++)
        {
            int y = bounds.Top + t * bounds.Height / 5;
            e.Graphics.DrawLine(grid, bounds.Left, y, bounds.Right, y);
            double v = AxisMode == 2 ? Math.Exp(Math.Log(vMax) - t * (Math.Log(vMax)-Math.Log(vMin))/5) : vMax - t * (vMax - vMin) / 5;
            double i = AxisMode == 2 ? Math.Exp(Math.Log(iMax) - t * (Math.Log(iMax)-Math.Log(iMin))/5) : iMax - t * (iMax - iMin) / 5;
            e.Graphics.DrawString($"{voltageUnit?.Convert(v):0.###}", smallFont, Brushes.SteelBlue, 4, y - 8);
            e.Graphics.DrawString($"{currentUnit?.Convert(i):0.###}", smallFont, Brushes.SeaGreen, bounds.Right + 5, y - 8);
        }
        e.Graphics.DrawRectangle(axis, bounds);
        e.Graphics.DrawString("电压 " + voltageUnit?.Label, smallFont, Brushes.SteelBlue, 5, bounds.Bottom + 10);
        e.Graphics.DrawString("电流 " + currentUnit?.Label, smallFont, Brushes.SeaGreen, bounds.Right - 80, bounds.Bottom + 10);
        e.Graphics.DrawString($"-{WindowSeconds} 秒", smallFont, labelBrush, bounds.Left + bounds.Width / 2 - 25, bounds.Bottom + 10);
        var voltagePoints = new List<PointF>(bounds.Width);
        var currentPoints = new List<PointF>(bounds.Width);
        // Aggregate into screen columns while preserving min/max spikes.
        int lastX = -1; double vs = 0, cs = 0; int count = 0;
        double vLow = double.PositiveInfinity, vHigh = double.NegativeInfinity;
        double iLow = double.PositiveInfinity, iHigh = double.NegativeInfinity;
        void Flush()
        {
            if (count == 0) return;
            float vy = Map(vs / count, vMin, vMax, bounds, AxisMode == 2);
            float iy = Map(cs / count, iMin, iMax, bounds, AxisMode == 2);
            if (float.IsFinite(vy)) voltagePoints.Add(new(lastX, vy));
            if (float.IsFinite(iy)) currentPoints.Add(new(lastX, iy));
            float vlo = Map(vLow, vMin, vMax, bounds, AxisMode == 2), vhi = Map(vHigh, vMin, vMax, bounds, AxisMode == 2);
            float ilo = Map(iLow, iMin, iMax, bounds, AxisMode == 2), ihi = Map(iHigh, iMin, iMax, bounds, AxisMode == 2);
            if (float.IsFinite(vlo) && float.IsFinite(vhi)) e.Graphics.DrawLine(vPen, lastX, vlo, lastX, vhi);
            if (float.IsFinite(ilo) && float.IsFinite(ihi)) e.Graphics.DrawLine(iPen, lastX, ilo, lastX, ihi);
        }
        for (int n = first; n < data.Length; n++)
        {
            int x = bounds.Left + (int)Math.Clamp((data[n].Seconds - start) / WindowSeconds * bounds.Width, 0, bounds.Width);
            if (x != lastX)
            {
                Flush(); lastX = x; vs = cs = 0; count = 0;
                vLow = iLow = double.PositiveInfinity;
                vHigh = iHigh = double.NegativeInfinity;
            }
            vs += data[n].Voltage; cs += data[n].Current; count++;
            vLow = Math.Min(vLow, data[n].VoltageMin); vHigh = Math.Max(vHigh, data[n].VoltageMax);
            iLow = Math.Min(iLow, data[n].CurrentMin); iHigh = Math.Max(iHigh, data[n].CurrentMax);
        }
        Flush();
        if (voltagePoints.Count > 1) e.Graphics.DrawLines(vPen, voltagePoints.ToArray());
        if (currentPoints.Count > 1) e.Graphics.DrawLines(iPen, currentPoints.ToArray());
    }

    private static float Map(double value, double low, double high, Rectangle box, bool logarithmic) =>
        logarithmic ? (value <= 0 ? float.NaN : box.Bottom - (float)(Math.Log(value / low) / Math.Log(high / low) * box.Height)) :
        box.Bottom - (float)((value - low) / (high - low) * box.Height);

    private static void Expand(ref double low, ref double high)
    {
        double pad = Math.Max((high - low) * 0.1, Math.Max(Math.Abs(low), Math.Abs(high)) * 0.01);
        pad = Math.Max(pad, 1e-9);
        low -= pad; high += pad;
    }
}

using System.Diagnostics;
using System.ComponentModel;
using System.Drawing.Drawing2D;

namespace IoTPowerSample;

internal static class Program
{
    [STAThread]
    private static void Main()
    {
        ApplicationConfiguration.Initialize();
        try { Application.Run(new MainForm(FindProjectRoot())); }
        catch (Exception ex) { MessageBox.Show(ex.Message, "IoT Power CC", MessageBoxButtons.OK, MessageBoxIcon.Error); }
    }

    private static string FindProjectRoot()
    {
        for (DirectoryInfo? folder = new(AppContext.BaseDirectory); folder is not null; folder = folder.Parent)
            if (File.Exists(Path.Combine(folder.FullName, "IOTPower3.0.0.0", "iot_parser.dll")))
                return folder.FullName;
        throw new FileNotFoundException("请从 SDK 项目目录构建运行；未找到 IOTPower3.0.0.0/iot_parser.dll");
    }
}

internal readonly record struct Bucket(double Seconds, double Voltage, double VoltageMin,
    double VoltageMax, double Current, double CurrentMin, double CurrentMax);

internal readonly record struct Snapshot(Bucket[] History, double Voltage, double Current,
    double Power, long Packets, long Missing, long Duplicate, long Reverse, string Status);

internal sealed class Sampler : IDisposable
{
    private readonly Device device;
    private readonly object gate = new();
    private readonly Queue<Bucket> history = new();
    private CancellationTokenSource? cancellation;
    private Task? worker;
    private double voltage, current, power;
    private long packets, missing, duplicate, reverse;
    private string status = "等待连接";
    private long sampleOffset;

    public Sampler(Device device) => this.device = device;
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
            status = "正在连接 " + deviceId;
        }
        worker = Task.Run(() => Capture(deviceId, cancellation.Token));
    }

    public void Stop() => cancellation?.Cancel();

    public string[] ListDevices() => device.ListDevices();

    public Snapshot Read()
    {
        lock (gate)
            return new(history.ToArray(), voltage, current, power,
                packets, missing, duplicate, reverse, status);
    }

    private void Capture(string deviceId, CancellationToken token)
    {
        uint? previousId = null;
        try
        {
            device.Open(deviceId);
            lock (gate) status = "正在采集 " + deviceId;
            while (!token.IsCancellationRequested)
            {
                byte result = device.ParseNext();
                if (result == 255) throw new InvalidOperationException("设备已断开 (iot_parse=255)");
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
                    double vSum = 0, iSum = 0;
                    double vMin = double.PositiveInfinity, iMin = double.PositiveInfinity;
                    double vMax = double.NegativeInfinity, iMax = double.NegativeInfinity;
                    for (int n = 0; n < 100; n++)
                    {
                        var (v, i) = device.Sample(b * 100 + n);
                        if (!double.IsFinite(v) || !double.IsFinite(i))
                            throw new InvalidOperationException($"第 {id} 包含非有限采样值");
                        vSum += v; iSum += i; powerSum += v * i;
                        vMin = Math.Min(vMin, v); vMax = Math.Max(vMax, v);
                        iMin = Math.Min(iMin, i); iMax = Math.Max(iMax, i);
                    }
                    buckets[b] = new((offset + b * 100 + 50) / 10000.0,
                        vSum / 100, vMin, vMax, iSum / 100, iMin, iMax);
                    voltageSum += vSum; currentSum += iSum;
                }
                sampleOffset = offset + 800;
                lock (gate)
                {
                    foreach (Bucket bucket in buckets) history.Enqueue(bucket);
                    while (history.Count > 61000) history.Dequeue();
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
    private readonly ComboBox window = new() { DropDownStyle = ComboBoxStyle.DropDownList, Width = 78 };
    private readonly Button connect = new() { Text = "连接", Width = 90 };
    private readonly Button refresh = new() { Text = "刷新", Width = 70 };
    private readonly Button stop = new() { Text = "断开", Width = 70, Enabled = false };
    private readonly Label voltage = NewValueLabel();
    private readonly Label current = NewValueLabel();
    private readonly Label power = NewValueLabel();
    private readonly Label status = new() { AutoSize = false, Width = 210, Height = 44 };
    private readonly Label counters = new() { AutoSize = false, Width = 210, Height = 50 };
    private readonly Plot plot = new() { Dock = DockStyle.Fill };
    private readonly UnitScale voltageUnit = new("V"), currentUnit = new("A", 2), powerUnit = new("W");
    private bool closing;

    private static Label NewValueLabel() => new()
    {
        Dock = DockStyle.Top, Height = 43, Font = new Font("Segoe UI", 20, FontStyle.Bold),
        ForeColor = Color.FromArgb(25, 50, 80), Text = "—"
    };

    public MainForm(string projectRoot)
    {
        Text = "IoT Power CC · .NET 样例";
        MinimumSize = new Size(850, 560);
        Size = new Size(1180, 730);
        BackColor = Color.White;
        Font = new Font("Microsoft YaHei UI", 9);
        sampler = new(new Device(projectRoot));

        var sidebar = new Panel { Dock = DockStyle.Left, Width = 245, BackColor = Color.FromArgb(242, 243, 245), Padding = new Padding(14) };
        Controls.Add(plot);
        Controls.Add(sidebar);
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
        left.Controls.Add(new Label { Text = "时间窗口", Width = 210, Height = 24 });
        window.Items.AddRange(["10 秒", "30 秒", "60 秒"]);
        window.SelectedIndex = 0;
        left.Controls.Add(window);
        left.Controls.Add(status);
        left.Controls.Add(counters);
        left.Controls.Add(new Label { Width = 210, Height = 80,
            Text = "单位按 980 / 1200 滞回自动换算。当前设备的电流原值按 mA 处理；功率由每个采样点的 V × A 计算。" });

        refresh.Click += (_, _) => RefreshDevices();
        connect.Click += (_, _) =>
        {
            if (devices.SelectedItem is not string id) return;
            sampler.Start(id);
            connect.Enabled = refresh.Enabled = devices.Enabled = false;
            stop.Enabled = true;
        };
        stop.Click += (_, _) => { sampler.Stop(); stop.Enabled = false; };
        window.SelectedIndexChanged += (_, _) => plot.WindowSeconds = (window.SelectedIndex + 1) switch { 1 => 10, 2 => 30, _ => 60 };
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

    private void RefreshUi()
    {
        if (closing) { if (!sampler.IsRunning) Close(); return; }
        Snapshot data = sampler.Read();
        if (data.Packets > 0)
        {
            voltageUnit.Update(data.Voltage);
            currentUnit.Update(data.Current);
            powerUnit.Update(data.Power);
            voltage.Text = voltageUnit.Format(data.Voltage);
            current.Text = currentUnit.Format(data.Current);
            power.Text = powerUnit.Format(data.Power);
            plot.SetData(data.History, voltageUnit, currentUnit);
        }
        status.Text = data.Status;
        counters.Text = $"包 {data.Packets}  ·  缺号 {data.Missing}\n重复 {data.Duplicate}  ·  倒序 {data.Reverse}";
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
        using var iPen = new Pen(Color.FromArgb(0, 160, 105), 1.7f);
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
        for (int n = first; n < data.Length; n++)
        {
            vMin = Math.Min(vMin, data[n].VoltageMin); vMax = Math.Max(vMax, data[n].VoltageMax);
            iMin = Math.Min(iMin, data[n].CurrentMin); iMax = Math.Max(iMax, data[n].CurrentMax);
        }
        Expand(ref vMin, ref vMax); Expand(ref iMin, ref iMax);
        for (int t = 0; t <= 5; t++)
        {
            int y = bounds.Top + t * bounds.Height / 5;
            e.Graphics.DrawLine(grid, bounds.Left, y, bounds.Right, y);
            double v = vMax - t * (vMax - vMin) / 5;
            double i = iMax - t * (iMax - iMin) / 5;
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
            voltagePoints.Add(new(lastX, Map(vs / count, vMin, vMax, bounds)));
            currentPoints.Add(new(lastX, Map(cs / count, iMin, iMax, bounds)));
            e.Graphics.DrawLine(vPen, lastX, Map(vLow, vMin, vMax, bounds), lastX, Map(vHigh, vMin, vMax, bounds));
            e.Graphics.DrawLine(iPen, lastX, Map(iLow, iMin, iMax, bounds), lastX, Map(iHigh, iMin, iMax, bounds));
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

    private static float Map(double value, double low, double high, Rectangle box) =>
        box.Bottom - (float)((value - low) / (high - low) * box.Height);

    private static void Expand(ref double low, ref double high)
    {
        double pad = Math.Max((high - low) * 0.1, Math.Max(Math.Abs(low), Math.Abs(high)) * 0.01);
        pad = Math.Max(pad, 1e-9);
        low -= pad; high += pad;
    }
}


import json
import math
import re


def api_path(version='1.10'):
    if version not in ('1.9', '1.10'):
        raise ValueError('Choose API 1.9 or 1.10 explicitly')
    return f'/v{version}/?user=oper'


def integer(value, low, high):
    if isinstance(value, bool) or not isinstance(value, int) or not low <= value <= high:
        raise ValueError('Integer outside permitted range')
    return value


def request(name, params=None, ident=None):
    result = {'req': name}
    if ident is not None:
        result['id'] = integer(ident, 1, 4294967295)
    if params is not None:
        result['params'] = params
    return result


def encode(message):
    text = json.dumps(message, separators=(',', ':'), ensure_ascii=True)
    if '\\' in text:
        raise ValueError('API v1.9 JSON character escapes are not supported')
    return text


def filename(value):
    if not isinstance(value, str) or not re.fullmatch(r'[A-Za-z0-9 _.-]{1,63}', value) or not value.endswith(('.scn', '.pl')):
        raise ValueError('Use an exact ASCII root scene or playlist filename')
    return value


def recall(file, fade_ms=0):
    return request('modePlayback', {'op': 'File', 'file': filename(file), 'cnt': 0, 'fadeMs': integer(fade_ms, 0, 4294967295)})


def colour(values, resolution='8Bit', fade_ms=0):
    if resolution not in ('8Bit', '16Bit') or len(values) not in (3, 4, 5):
        raise ValueError('Choose RGB, RGBW or RGBWX and a supported resolution')
    values = [integer(v, 0, 255 if resolution == '8Bit' else 65535) for v in values]
    return request('modePlayback', {'op': 'Color', 'color': values, 'colorRes': resolution, 'durMs': 0, 'fadeMs': integer(fade_ms, 0, 4294967295)})


def intensity(percent, output='Pix', priority=None):
    if isinstance(percent, bool) or not isinstance(percent, (int, float)) or not math.isfinite(percent) or not 0 <= percent <= 100:
        raise ValueError('Intensity must be finite and between 0 and 100 percent')
    if not re.fullmatch(r'Pix|Aux:[1-9][0-9]*', output):
        raise ValueError('Invalid output')
    if priority not in (None, 'Lo', 'Hi'):
        raise ValueError('Invalid programmed priority')
    op = 'Set' if priority is None else priority + 'Set'
    return request('progInt', {'item': [{'out': output, 'op': op, 'fc': int(percent * 255 / 100 + .5), 'durMs': 0}]})


def dashboard_commands(scene='Example.scn', playlist='Example.pl', channels=3, palette=None):
    if channels not in (3, 4, 5):
        raise ValueError('Invalid channel count')
    commands = [('Live', request('modeLive')), ('Blank', request('modePlayback', {'op': 'Blank'})),
                ('Freeze', request('modePlayback', {'op': 'Freeze'})), ('Stop transient mode', request('modeCtrl', {'op': 'Stop'})),
                ('Recall scene', recall(scene)), ('Recall playlist', recall(playlist))]
    for label, op in [('Play', 'Play'), ('Pause', 'Paus'), ('Pause toggle', 'PausTog'), ('Restart item', 'Rst'),
                      ('Previous item', 'Prv'), ('Next item', 'Nxt'), ('Previous recording', 'PrvRec'), ('Next recording', 'NxtRec')]:
        commands.append((label, request('playbackCtrl', {'op': op})))
    for output in ['Pix', 'Aux:1']:
        for level in [0, 10, 25, 50, 75, 100]:
            commands.append((f'{output} intensity {level} percent', intensity(level, output)))
    defaults = [[255, 0, 0], [255, 128, 0], [255, 255, 0], [0, 255, 0], [0, 255, 255], [0, 0, 255],
                [128, 0, 255], [255, 0, 255], [255, 255, 255], [255, 240, 200], [235, 245, 255], [0, 0, 0]]
    for i, value in enumerate(palette if palette is not None else [v + [0] * (channels - 3) for v in defaults], 1):
        if len(value) != channels:
            raise ValueError('Palette does not match commissioned pixel colour type')
        commands.append((f'Palette {i}', colour(value)))
    commands.extend([('Read status', request('statusRead')), ('Read capabilities', request('constantRead')),
                     ('Read telemetry', request('statisticRead')), ('Read visible catalogue data', request('fileList', {'pattern': ['*.scn', '*.pl']}))])
    return commands


def validate_response(body, message):
    if not isinstance(body, dict) or body.get('resp') != message['req']:
        raise ValueError('Unexpected response type')
    if 'id' in message and (type(body.get('id')) is not int or body['id'] != message['id']):
        raise ValueError('Response ID mismatch')
    if 'error' in body:
        raise ValueError('Controller rejected request: ' + json.dumps(body['error']))
    if not isinstance(body.get('result'), dict):
        raise ValueError('Missing or invalid response result')
    return body['result']


def telemetry(constants, statistics):
    def obj(value):
        return value if isinstance(value, dict) else {}

    def number(value, low=None, high=None):
        if isinstance(value, bool) or not isinstance(value, (int, float)) or not -1e30 <= value <= 1e30 or not math.isfinite(value):
            return None
        return value if (low is None or value >= low) and (high is None or value <= high) else None

    def item(value, index):
        return value[index] if isinstance(value, list) and index < len(value) else None

    def milli(value):
        return value / 1000 if type(value) is int and 0 <= value <= 4294967295 else None

    dev = obj(obj(constants).get('dev'))
    measured = obj(obj(statistics).get('dev'))
    temperatures = obj(measured.get('temp'))
    temperature = number(temperatures.get('current'))
    count = dev.get('pwrBanksIn', 0)
    volts = measured.get('bankVolt')
    banks = []
    if type(count) is int and 0 <= count <= 255:
        banks = [milli(item(volts, i)) for i in range(count)]
    powered = obj(obj(statistics).get('pixPwrOuts'))
    voltage_supported = dev.get('pwrPixVolts') if type(dev.get('pwrPixVolts')) is bool else None
    ports = dev.get('pixPorts', 0)
    fuses = []
    if dev.get('pwrOut') is True and type(ports) is int and 0 <= ports <= 255:
        for i in range(ports):
            active = item(powered.get('fuseGood'), i)
            active = active if type(active) is bool else None
            status = item(powered.get('stat'), i)
            fuses.append({'port': i + 1, 'good': active, 'output_active': active,
                          'status': status if status in ('Good', 'Inactv', 'OvrCur') else None,
                          'current_a': milli(item(powered.get('current'), i)),
                          'voltage_v': milli(item(powered.get('voltage'), i)) if voltage_supported is True else None})
    return {'temperature_c': temperature, 'cpu_temperature_c': temperature,
            'cpu_temperature_min_c': number(temperatures.get('min')),
            'cpu_temperature_max_c': number(temperatures.get('max')),
            'cpu_usage_percent': number(measured.get('cpu'), 0, 100),
            'bank_voltages_v': banks, 'fuses': fuses, 'port_voltage_supported': voltage_supported,
            'power_telemetry_supported': dev.get('pwrOut') is True, 'validity': 'fresh response only; caller must expire after communication loss'}

import re, csv, pathlib, math, ast

HEADER = pathlib.Path('../../openquatt/includes/performance/detail/hp_perf_map_v2_data.h')
text = HEADER.read_text()

def extract_list(name):
    m = re.search(rf'inline constexpr [^;]*\b{name}\b[^{{]*{{([^}}]*)}}', text, re.S)
    if not m:
        raise ValueError(f'Cannot find {name}')
    nums = re.findall(r'[-+]?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?', m.group(1))
    return [float(n) for n in nums]

SUPPLY = extract_list('SUPPLY_C')
AMBIENT = extract_list('AMBIENT_C')
FREQ = extract_list('FREQUENCY_HZ')

def parse_3d(name):
    pattern = rf'inline constexpr float {name}\[N_SUPPLY\]\[N_AMBIENT\]\[N_FREQUENCY\] =\s*{{(.*?)}};'
    m = re.search(pattern, text, re.S)
    if not m:
        raise ValueError(f'Cannot find 3D array {name}')
    block = m.group(1)
    block = re.sub(r'//.*', '', block)
    block = block.replace('MISSING', 'None')
    block = re.sub(r'(?<=\d)f\b', '', block)
    block = block.replace('{', '[').replace('}', ']')
    block = ' '.join(block.split())
    data = ast.literal_eval(block)
    return data

PTH = parse_3d('PTH_W')
COP = parse_3d('COP')

out_path = pathlib.Path('hp_perf_map_v2.tsv')
with out_path.open('w', newline='') as f:
    writer = csv.writer(f, delimiter='\t')
    writer.writerow(['Supply temp', 'Ambient temp', 'Frequency', 'Power', 'COP'])
    for i, sup in enumerate(SUPPLY):
        for j, amb in enumerate(AMBIENT):
            for k, freq in enumerate(FREQ):
                power = PTH[i][j][k]
                cop = COP[i][j][k]
                writer.writerow([sup, amb, freq, power, cop])

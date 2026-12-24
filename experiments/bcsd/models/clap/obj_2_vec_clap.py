import torch.multiprocessing
import torch
import json
from transformers import AutoModel, AutoTokenizer
import subprocess
import os
import shutil
from pathlib import Path

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL_PATH = os.environ.get("CLAP_MODEL_PATH", os.path.join(HERE, "model", "asm"))
SCRIPT_PATH = os.environ.get("CLAP_PROCESS_ASM", os.path.join(HERE, "scripts", "process_asm.py"))
IDA_PATH = Path(os.environ.get("IDA_PATH") or shutil.which("idat64") or "/opt/idapro/idat64")
TEMP_FILE_DIR = os.environ.get("CLAP_TEMP_DIR", os.path.join(HERE, "temp_file_dir"))

#get the bin info
def bin2pkl_ida(file):
    file_path=Path(file).resolve()
    file=Path(file)

    #jubge the file is exist or not
    if not file.exists():
        raise FileNotFoundError()
    os.makedirs(TEMP_FILE_DIR, exist_ok=True)
    os.environ["CLAP_TEMP_DIR"] = TEMP_FILE_DIR
    cmd = [str(IDA_PATH),"-c","-A",f'-S"{SCRIPT_PATH}"',  f'{file}']
    cmd=" ".join(cmd)
    subprocess.run(cmd,shell=True)
    return  0

def clap_get_embed(obj_file):

    bin2pkl_ida(file=obj_file)
    obj_file=Path(obj_file)

    asm_json_file=f"{TEMP_FILE_DIR}/{obj_file.name}.json"

    with open(asm_json_file,"r") as f:
        func_asm_dict:dict=json.load(f)

    func_name_list=list(func_asm_dict.keys())
    asm_inputs=list(func_asm_dict.values())

    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")

    asm_tokenizer = AutoTokenizer.from_pretrained(MODEL_PATH, trust_remote_code=True)
    asm_encoder = AutoModel.from_pretrained(MODEL_PATH, trust_remote_code=True).to(device)

    embeddings_list = []
    batch_size = 32
    with torch.no_grad():
        for start in range(0, len(asm_inputs), batch_size):
            batch = asm_inputs[start:start + batch_size]
            asm_input = asm_tokenizer(batch, padding=True, pad_to_multiple_of=8, return_tensors="pt", verbose=False)
            asm_input = asm_input.to(device)
            asm_embedding = asm_encoder(**asm_input)
            embeddings_list.extend(asm_embedding.cpu().numpy().tolist())

    # 创建映射字典 {函数名: 嵌入向量}
    name_to_embedding = {
        func_name: embedding
        for func_name, embedding in zip(func_name_list, embeddings_list)
    }

    return name_to_embedding

def main():
    input_obj_file="/home/wr/my_lib/my_paper/func_split/work/libpcap-O0-mean/libpcap-1.10.5/bpf_filter.o"

    output_dir = "/home/wr/my_lib/my_paper/func_split/bcsd_model/CLAP/temp_file_dir"  # 指定输出目录
    
    # 确保输出目录存在
    os.makedirs(output_dir, exist_ok=True)
    name_to_embedding=clap_get_embed(input_obj_file)

    # 保存为JSON文件
    output_path = Path(output_dir) / "function_embeddings.json"
    with open(output_path, 'w') as f:
        json.dump(name_to_embedding, f, indent=2)
    
    print(f"Saved embeddings for {len(name_to_embedding)} functions to {output_path}")

if __name__=="__main__":
    main()
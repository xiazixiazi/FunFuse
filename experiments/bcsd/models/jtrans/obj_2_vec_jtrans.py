import torch
from transformers import BertTokenizer, BertModel
import subprocess
from typing import List, Tuple
# from pkl2vec  import func_str_step
from pathlib import Path
import pickle
from sklearn.metrics.pairwise import cosine_similarity
from data import gen_funcstr
import os,json,shutil

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL_PATH = os.environ.get("JTRANS_MODEL_PATH", os.path.join(HERE, "model", "jTrans-finetune"))
TOKENIZER_PATH = os.environ.get("JTRANS_TOKENIZER_PATH", os.path.join(HERE, "jtrans_tokenizer"))
SCRIPT_PATH = os.environ.get("JTRANS_IDA_SCRIPT", os.path.join(HERE, "datautils", "process_original_chang_savedir_test_use.py"))
IDA_PATH = Path(os.environ.get("IDA_PATH") or shutil.which("idat64") or "/opt/idapro/idat64")
TEMP_FILE_DIR = os.environ.get("JTRANS_TEMP_DIR", os.path.join(HERE, "temp_file_dir"))


class BinBertModel(BertModel):
    def __init__(self,config,add_pooling_layer=True):
        super().__init__(config)
        self.config=config
        self.embeddings.position_embeddings=self.embeddings.word_embeddings

#get the bin info
def bin2pkl_ida(file):
    file_path=Path(file).resolve()
    file=Path(file)

    #jubge the file is exist or not
    if not file.exists():
        raise FileNotFoundError()
    os.makedirs(TEMP_FILE_DIR, exist_ok=True)
    os.environ["JTRANS_TEMP_DIR"] = TEMP_FILE_DIR
    cmd = [str(IDA_PATH),"-c","-A",f'-S"{SCRIPT_PATH}"',  f'{file}']
    cmd=" ".join(cmd)
    subprocess.run(cmd,shell=True)
    return  0

def func_asm_normal(pickle_path:Path):
    '''
    preprocess the function in the binary by using the cfg and the asm_list 
    the pickle obj format is {funcaddr:[asm_list,rawbyte,cfg]}
    
    '''

    with open(pickle_path,"rb") as f:
        func_info=pickle.load(f)
    func_asm_str_normal={}
    for dict_key in func_info:
        func_info_item=func_info[dict_key]
        if len(func_info_item)>0:
            #func_info_transfor format is {func_addr:str}
            func_asm_process,group_indict_list=gen_funcstr(func_info_item,convert_jump=True)
            func_asm_str_normal[dict_key]=func_asm_process
    return func_asm_str_normal

def gen_all_func_embedding(tokenizer,model,func_asm_str:dict):
    '''
    get every function embedding in the binary 
    return obj is a dict, the format is {funcaddr:embedding}
    '''
    binary_func_embedding={}
    for dict_key in func_asm_str:
        pass
        ret1=tokenizer(func_asm_str[dict_key], add_special_tokens=True,max_length=512,padding='max_length',truncation=True,return_tensors='pt') #tokenize them
        seq1=ret1['input_ids']
        mask1=ret1['attention_mask']
        input_ids1, attention_mask1= seq1.cpu(),mask1.cpu()
        #input_ids1, attention_mask1= seq1.cuda(),mask1.cuda()
        output=model(input_ids=input_ids1,attention_mask=attention_mask1)
        anchor=output.pooler_output
        binary_func_embedding[dict_key]=anchor.detach().cpu()
    return binary_func_embedding


# def embedding_func_asm_jmpware(func_asm_jmpware):
#     '''
#     the func generate embedding of the function in the binary 

#     '''
#     model=BinBertModel.from_pretrained(MODEL_PATH)
#     model.eval()
#     device=torch.device("cpu")
#     model.to(device)
#     tokenzier=BertTokenizer.from_pretrained(TOKENIZER_PATH)

#     token_id=tokenzier(func_asm_jmpware, add_special_tokens=True,max_length=512,padding='max_length',truncation=True,return_tensors='pt') #tokenize them
#     seq1=token_id['input_ids']
#     mask1=token_id['attention_mask']
#     input_ids1, attention_mask1= seq1.cpu(),mask1.cpu()
#     #input_ids1, attention_mask1= seq1.cuda(),mask1.cuda()
#     output=model(input_ids=input_ids1,attention_mask=attention_mask1)
#     anchor=output.pooler_output
#     func_embedding=anchor.detach().cpu()
#     return func_embedding

def embedding_func_asm_jmpware(func_asm_jmpware):
    '''
    生成函数汇编代码的嵌入向量
    '''
    model = BinBertModel.from_pretrained(MODEL_PATH)
    model.eval()
    device = torch.device("cuda" if torch.cuda.is_available() else "cpu")
    model.to(device)
    tokenizer = BertTokenizer.from_pretrained(TOKENIZER_PATH)

    # batched forward: tokenizing/encoding ALL functions in one 512-wide
    # batch blows GPU memory on large binaries (binutils khaos: 8.5 GiB)
    batch_size = 32
    all_embeddings = []
    for start in range(0, len(func_asm_jmpware), batch_size):
        batch = func_asm_jmpware[start:start + batch_size]
        token_ids = tokenizer(
            batch,
            add_special_tokens=True,
            max_length=512,
            padding='max_length',
            truncation=True,
            return_tensors='pt'
        )
        input_ids = token_ids['input_ids'].to(device)
        attention_mask = token_ids['attention_mask'].to(device)
        with torch.no_grad():
            outputs = model(input_ids=input_ids, attention_mask=attention_mask)
        all_embeddings.append(outputs.pooler_output.detach().cpu())
    embeddings = torch.cat(all_embeddings, dim=0)
    return embeddings

def jtrans_get_embed(input_obj_file):

    # input_obj_file="/home/test/my_lib/key_bb_adversary/CriticalBlockPass_llvm_12_module_analysis/coreutils_analysis/original_objs/cat_orig.o"
    
    # output_dir = "/home/test/my_lib/key_bb_adversary_dataset/jtrans_model/temp_file_dir/output_embeddings"  # 指定输出目录
    
    # # 确保输出目录存在
    # os.makedirs(output_dir, exist_ok=True)

    bin2pkl_ida(input_obj_file)

    pkl_file_path=Path(TEMP_FILE_DIR)/f"{Path(input_obj_file).name}.pkl"

    func_asm_str_normal={}
    func_asm_str_normal=func_asm_normal(pkl_file_path)

    # 准备数据
    func_names = list(func_asm_str_normal.keys())
    asm_strings = list(func_asm_str_normal.values())
    
    # 获取所有函数的嵌入向量 [num_funcs, embedding_dim]
    func_embeddings = embedding_func_asm_jmpware(asm_strings)
    
    # 转换为Python列表格式
    embeddings_list = func_embeddings.numpy().tolist()
    
    # 创建映射字典 {函数名: 嵌入向量}
    name_to_embedding = {
        func_name: embedding 
        for func_name, embedding in zip(func_names, embeddings_list)
    }
    
    return name_to_embedding
    
def main():
    input_obj_file="/home/wr/my_lib/my_paper/func_split/work/libpcap-O0-mean/libpcap-1.10.5/bpf_filter.o"

    output_dir = "/home/wr/my_lib/my_paper/func_split/bcsd_model/jtrans_model/temp_file_dir/output_embeddings"  # 指定输出目录
    
    # 确保输出目录存在
    os.makedirs(output_dir, exist_ok=True)
    name_to_embedding=jtrans_get_embed(input_obj_file)

    # 保存为JSON文件
    output_path = Path(output_dir) / "function_embeddings.json"
    with open(output_path, 'w') as f:
        json.dump(name_to_embedding, f, indent=2)
    
    print(f"Saved embeddings for {len(name_to_embedding)} functions to {output_path}")

     
    # # 创建映射字典 {函数名: 嵌入向量张量}
    # name_to_embedding = {
    #     func_name: embedding 
    #     for func_name, embedding in zip(func_names, func_embeddings)
    # }
    
    # # 保存为 pickle 文件
    # output_path = Path(output_dir) / "function_embeddings.pkl"
    # with open(output_path, 'wb') as f:  # 注意 'wb' 表示二进制写入
    #     pickle.dump(name_to_embedding, f)
    
    # print(f"Saved embeddings for {len(func_names)} functions to {output_path}")

    # with open("function_embeddings.pkl", 'rb') as f:
    #     loaded_embeddings = pickle.load(f)
    
    # # 访问特定函数的嵌入
    # func_embedding = loaded_embeddings["function_name"]
    # print(func_embedding.shape)  # 输出嵌入向量的维度

if __name__=="__main__":
    main()